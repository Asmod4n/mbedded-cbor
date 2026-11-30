#include "rfc8746.hpp"
#include "small_stack.hpp"
#include "reference.hpp"
#include <cbor/structs.hpp>
#include "threads.hpp"
#include "owned_copy.hpp"
#include "item_head.hpp"
#include <cbor/diagnostic_notation.hpp>

#include <bit>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <random>
#include <ranges>
#include <span>
#include <memory_resource>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using namespace std::string_literals;
using namespace std::string_view_literals;
using cbor::error;

namespace
{

cbor::lazy lazy_of(std::string const &document)
{
    auto const l = test::make_lazy_from_copy(document);
    REQUIRE(l.has_value());
    return *l;
}

value value_at(cbor::lazy const &l)
{
    auto const v = test::make_value_from_item(l);
    REQUIRE(v.has_value());
    return *v;
}

cbor::lazy at_key(cbor::lazy const &l, std::string_view const key)
{
    auto const r = l.at(key);
    REQUIRE(r.has_value());
    return *r;
}

cbor::lazy at(cbor::lazy const &l, std::size_t const index)
{
    auto const r = l.at(index);
    REQUIRE(r.has_value());
    return *r;
}

cbor::lazy at_key(cbor::lazy const &l, std::int64_t const key)
{
    auto const r = l.at(key);
    REQUIRE(r.has_value());
    return *r;
}

} // namespace

// Ported from test.rb: 'lazy: basic key access (string, integer, mixed)'.
TEST_CASE("lazy: key access by string and by integer")
{
    std::string const a =
        "\xa2\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x61" "b"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x02"s;
    CHECK(value_at(at_key(lazy_of(a), "a")) == V(1));
    std::string const b =
        "\xa2\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x63one\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x63two"s;
    CHECK(value_at(at_key(lazy_of(b), 1)) == V("one"s));
    CHECK(value_at(at_key(lazy_of(b), 2)) == V("two"s));
    std::string const c =
        "\xa3\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x63int\x63str"
        "\x61s\x1b\x00\x00\x00\x00\x00\x00\x00\x64\x61" "c"s;
    CHECK(value_at(at_key(lazy_of(c), 1)) == V("int"s));
    CHECK(value_at(at_key(lazy_of(c), "str")) == V("s"s));
    CHECK(value_at(at_key(lazy_of(c), 100)) == V("c"s));
}

// Ported from test.rb: 'lazy: access errors — empty, missing, out-of-bounds'. Each Ruby error class
// has its own error here: IndexError index_out_of_bounds, KeyError key_not_found, TypeError
// not_indexable.
TEST_CASE("lazy: access errors")
{
    std::string const empty_array = "\x80"s;
    std::string const empty_map = "\xa0"s;
    std::string const one = "\xa1\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01"s;
    std::string const three =
        "\x83\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s;
    std::string const scalar = "\x1b\x00\x00\x00\x00\x00\x00\x00\x2a"s;
    auto const at_0 = lazy_of(empty_array).at(0);
    CHECK_EQ(at_0.error(), error::index_out_of_bounds);
    auto const x = lazy_of(empty_map).at("x");
    CHECK_EQ(x.error(), error::key_not_found);
    auto const missing = lazy_of(one).at("missing");
    CHECK_EQ(missing.error(), error::key_not_found);
    auto const at_99 = lazy_of(three).at(99);
    CHECK_EQ(at_99.error(), error::index_out_of_bounds);
    auto const invalid = lazy_of(three).at("invalid");
    CHECK_EQ(invalid.error(), error::not_indexable);
    auto const found = lazy_of(scalar).at("key");
    CHECK_EQ(found.error(), error::not_indexable);
    auto const at_0_2 = lazy_of(one).at(0);
    CHECK_EQ(at_0_2.error(), error::key_not_found);
    auto const at_0_3 = lazy_of(three).at(0);
    CHECK(value_at(*at_0_3) == V(1));
    auto const at_0_4 = lazy_of(scalar).at(0);
    CHECK_EQ(at_0_4.error(), error::not_indexable);
    auto const at_0_5 = lazy_of(empty_map).at(0);
    CHECK_EQ(at_0_5.error(), error::key_not_found);
}

namespace
{

cbor::lazy lazy_of_edn(std::string_view const edn)
{
    auto const bytes = cbor::diag2cbor(edn);
    REQUIRE(bytes.has_value());
    return lazy_of(*bytes);
}

template <class Argument>
constexpr bool at_accepts = requires(cbor::lazy const &l, Argument const argument) { l.at(argument); };

} // namespace

// The owner decided that at is the one step of a lazy: an integer reads the integer key of a map and the element of an
// array, as the path $[n] does (RFC 9535 2.3.3 for the array). So at(1) on a map reads the key 1, and the same number
// never reads two different things in one node.
TEST_CASE("lazy: at reads an integer key of a map and an element of an array")
{
    cbor::lazy const root = lazy_of_edn(R"([{1: "one"}, 7])");
    CHECK(value_at(at(root, 1)) == V(7));
    CHECK(value_at(at(at(root, 0), 1)) == V("one"s));
    auto const at_0 = at(root, 0).at(0);
    CHECK_EQ(at_0.error(), error::key_not_found);
    auto const at_1 = root.at(1);
    CHECK(value_at(*at_1) == V(7));
    auto const at_minus_1 = lazy_of_edn(R"({-1: "minus"})").at(-1);
    CHECK(value_at(*at_minus_1) == V("minus"s));
    auto const found = root.at(std::numeric_limits<std::size_t>::max());
    CHECK_EQ(found.error(), error::index_out_of_bounds);
}

// Each integer type is an exact match of the template, so a literal and a std::size_t loop variable both pass with no
// conversion. A string literal and a std::string are no integer, so they take the text key. bool and the character
// types do not compile: at('a') would read the key 97, and a program that writes it means a text. A double and a null
// pointer are no integer and no text.
TEST_CASE("lazy: at takes a text, every integer type and no bool, character, float or null pointer")
{
    cbor::lazy const map = lazy_of_edn(R"({0: "zero", 1: "one", -1: "minus one", "a": "text"})");
    cbor::lazy const array = lazy_of_edn(R"(["first", "second"])");
    std::size_t const i = 1;
    auto const at_0 = map.at(0);
    CHECK(value_at(*at_0) == V("zero"s));
    auto const at_1 = map.at(1);
    CHECK(value_at(*at_1) == V("one"s));
    auto const at_minus_1 = map.at(-1);
    CHECK(value_at(*at_minus_1) == V("minus one"s));
    auto const at_i = map.at(i);
    CHECK(value_at(*at_i) == V("one"s));
    auto const at_0_2 = array.at(0);
    CHECK(value_at(*at_0_2) == V("first"s));
    auto const at_1_2 = array.at(1);
    CHECK(value_at(*at_1_2) == V("second"s));
    auto const at_i_2 = array.at(i);
    CHECK(value_at(*at_i_2) == V("second"s));
    auto const at_minus_1_2 = array.at(-1);
    CHECK_EQ(at_minus_1_2.error(), error::index_out_of_bounds);
    auto const a = map.at("a");
    CHECK(value_at(*a) == V("text"s));
    auto const found = map.at(std::string("a"));
    CHECK(value_at(*found) == V("text"s));
    auto const a_2 = array.at("a");
    CHECK_EQ(a_2.error(), error::not_indexable);
    CHECK(at_accepts<char const *>);
    CHECK(at_accepts<std::string>);
    CHECK(at_accepts<std::string_view>);
    CHECK(at_accepts<int>);
    CHECK(at_accepts<std::size_t>);
    CHECK(at_accepts<std::int64_t>);
    CHECK(at_accepts<std::uint64_t>);
    CHECK(at_accepts<signed char>);
    CHECK(at_accepts<unsigned char>);
    CHECK_FALSE(at_accepts<bool>);
    CHECK_FALSE(at_accepts<char>);
    CHECK_FALSE(at_accepts<wchar_t>);
    CHECK_FALSE(at_accepts<char8_t>);
    CHECK_FALSE(at_accepts<char16_t>);
    CHECK_FALSE(at_accepts<char32_t>);
    CHECK_FALSE(at_accepts<double>);
    CHECK_FALSE(at_accepts<std::nullptr_t>);
}

// RFC 8949 3.1 gives an integer key the range -2^64 to 2^64-1. at_key(std::int64_t) reached only -2^63 to 2^63-1. An
// unsigned 64-bit argument reaches the keys up to 2^64-1, and cbor::int128 the keys down to -2^64. A number outside the
// range is no CBOR integer, so no key matches it and no element has it as index.
TEST_CASE("lazy: at reaches every integer key of RFC 8949 3.1")
{
    cbor::lazy const map = lazy_of_edn(
        R"({9223372036854775808: "2^63", 18446744073709551615: "2^64-1", -9223372036854775809: "-2^63-1", )"
        R"(-18446744073709551616: "-2^64"})");
    auto const found = map.at(std::uint64_t{1} << 63);
    CHECK(value_at(*found) == V("2^63"s));
    auto const found_2 = map.at(std::numeric_limits<std::uint64_t>::max());
    CHECK(value_at(*found_2) == V("2^64-1"s));
#ifdef CBOR_HAS_INT128
    cbor::lazy const array = lazy_of_edn("[1, 2, 3]");
    cbor::int128 const two_to_64 = cbor::int128{1} << 64;
    auto const found_3 = map.at(-two_to_64);
    CHECK(value_at(*found_3) == V("-2^64"s));
    auto const found_4 = map.at(-(cbor::int128{1} << 63) - 1);
    CHECK(value_at(*found_4) == V("-2^63-1"s));
    auto const found_5 = map.at(two_to_64 - 1);
    CHECK(value_at(*found_5) == V("2^64-1"s));
    auto const found_6 = map.at(cbor::uint128{std::numeric_limits<std::uint64_t>::max()});
    CHECK(value_at(*found_6) == V("2^64-1"s));
    auto const found_7 = map.at(-two_to_64 - 1);
    CHECK_EQ(found_7.error(), error::key_not_found);
    auto const at_two_to_64 = map.at(two_to_64);
    CHECK_EQ(at_two_to_64.error(), error::key_not_found);
    auto const found_8 = map.at(cbor::uint128{1} << 64);
    CHECK_EQ(found_8.error(), error::key_not_found);
    auto const found_9 = array.at(-two_to_64 - 1);
    CHECK_EQ(found_9.error(), error::index_out_of_bounds);
    auto const at_two_to_64_2 = array.at(two_to_64);
    CHECK_EQ(at_two_to_64_2.error(), error::index_out_of_bounds);
    auto const found_10 = array.at(cbor::uint128{1} << 64);
    CHECK_EQ(found_10.error(), error::index_out_of_bounds);
    auto const found_11 = array.at(cbor::int128{2});
    CHECK(value_at(*found_11) == V(3));
#endif
}

// A negative index is an error on an array and on a typed array (RFC 8746), as an index past the end is. Only the path
// $[-1] counts from the end. A scalar has no element and no key.
TEST_CASE("lazy: at with a negative index on an array and on a typed array")
{
    auto const at_minus_1 = lazy_of_edn("[1, 2, 3]").at(-1);
    CHECK_EQ(at_minus_1.error(), error::index_out_of_bounds);
    cbor::lazy const typed = lazy_of_edn("64(h'010203')");
    auto const at_minus_1_2 = typed.at(-1);
    CHECK_EQ(at_minus_1_2.error(), error::index_out_of_bounds);
    auto const at_2 = typed.at(2);
    CHECK(value_at(*at_2) == V(3));
    auto const at_minus_1_3 = lazy_of_edn("1").at(-1);
    CHECK_EQ(at_minus_1_3.error(), error::not_indexable);
    auto const at_1 = lazy_of_edn("1").at(1);
    CHECK_EQ(at_1.error(), error::not_indexable);
}

namespace
{

template <class Node>
std::string text_at(Node const &node)
{
    REQUIRE(node.has_value());
    auto const text = node->template get<std::string_view>();
    REQUIRE(text.has_value());
    return std::string(**text);
}

} // namespace

// The owner decided that at takes a key of any kind as an EDN literal. A key that is not an integer and not a text is
// compared by RFC 8949 5.6.1, as the same literal in a path compares it: a float by its value in any width, -0.0 as
// 0.0, a map by its pairs in any order. An integer literal is the integer key, as at(n) is.
TEST_CASE("lazy: at with an EDN literal reads a key of each kind")
{
    using namespace cbor::literals;
    cbor::lazy const map = lazy_of_edn(
        R"({h'01': "bytes", 1.5: "float", 0.0: "zero", NaN: "nan", [1, 2]: "array", {1: 2, 3: 4}: "map", )"
        R"(1(0): "tag", simple(16): "simple", true: "true", 2(h'010000000000000000'): "big", 1: "one", "a": "text"})");
    CHECK_EQ(text_at(map.at("h'01'"_edn)), "bytes");
    CHECK_EQ(text_at(map.at("1.5"_edn)), "float");
    CHECK_EQ(text_at(map.at("1.5_3"_edn)), "float");
    CHECK_EQ(text_at(map.at("-0.0"_edn)), "zero");
    CHECK_EQ(text_at(map.at("NaN"_edn)), "nan");
    CHECK_EQ(text_at(map.at("[1, 2]"_edn)), "array");
    CHECK_EQ(text_at(map.at("{3: 4, 1: 2}"_edn)), "map");
    CHECK_EQ(text_at(map.at("1(0)"_edn)), "tag");
    auto const found = map.at("0"_edn);
    CHECK_EQ(found.error(), error::key_not_found);
    CHECK_EQ(text_at(map.at("simple(16)"_edn)), "simple");
    CHECK_EQ(text_at(map.at("true"_edn)), "true");
    CHECK_EQ(text_at(map.at("2(h'010000000000000000')"_edn)), "big");
    CHECK_EQ(text_at(map.at("1"_edn)), "one");
    CHECK_EQ(text_at(map.at("\"a\""_edn)), text_at(map.at("a")));
    cbor::lazy const empty = lazy_of_edn("{}");
    auto const found_2 = empty.at("h'01'"_edn);
    CHECK_EQ(found_2.error(), error::key_not_found);
    auto const found_3 = empty.at("1.5"_edn);
    CHECK_EQ(found_3.error(), error::key_not_found);
    auto const found_4 = empty.at("[1, 2]"_edn);
    CHECK_EQ(found_4.error(), error::key_not_found);
    auto const found_5 = empty.at("1"_edn);
    CHECK_EQ(found_5.error(), error::key_not_found);
    auto const found_6 = empty.at("\"a\""_edn);
    CHECK_EQ(found_6.error(), error::key_not_found);
}

// An integer literal is an index on an array, as at(1) and $[1] are; a negative one is an error as at(-1) is. Any
// other literal is a key, so on an array, a typed array or a scalar it gives not_indexable. Tag 55799 has no meaning
// beyond the self-description (RFC 8949 3.4.6): it is read through on the key and on the literal, but 55799(1) is a
// tag and not an integer, so it is no index.
TEST_CASE("lazy: at with an EDN literal on an array, a typed array, a scalar and through tag 55799")
{
    using namespace cbor::literals;
    cbor::lazy const array = lazy_of_edn(R"(["x", "y"])");
    CHECK_EQ(text_at(array.at("1"_edn)), "y");
    auto const found = array.at("-1"_edn);
    CHECK_EQ(found.error(), error::index_out_of_bounds);
    auto const found_2 = array.at("55799(1)"_edn);
    CHECK_EQ(found_2.error(), error::not_indexable);
    auto const found_3 = array.at("h'01'"_edn);
    CHECK_EQ(found_3.error(), error::not_indexable);
    auto const found_4 = lazy_of_edn("64(h'0102')").at("h'01'"_edn);
    CHECK_EQ(found_4.error(), error::not_indexable);
    auto const found_5 = lazy_of_edn("1").at("h'01'"_edn);
    CHECK_EQ(found_5.error(), error::not_indexable);
    CHECK_EQ(text_at(lazy_of_edn(R"({55799(1.5): "x"})").at("1.5"_edn)), "x");
    CHECK_EQ(text_at(lazy_of_edn(R"({1.5: "x"})").at("55799(1.5)"_edn)), "x");
}

// RFC 8949 5.6.1 keeps a bignum and an integer of the same value apart in the generic data model, while at(n) and
// $[n] match a bignum key that holds n. A bignum literal that fits 64 bits is a key of another kind, so at must give
// what the same literal gives in a path, whatever that result is.
TEST_CASE("lazy: at with a bignum literal gives what the same path gives")
{
    using namespace cbor::literals;
    cbor::lazy const map = lazy_of_edn(R"({1: "one"})");
    auto const by_at = map.at("2(h'01')"_edn);
    auto const by_path = map.at_path<"$[2(h'01')]">();
    REQUIRE_EQ(by_at.has_value(), by_path.has_value());
    if (by_at)
        CHECK_EQ(text_at(by_at), text_at(by_path));
    else
        CHECK_EQ(by_at.error(), by_path.error());
}

// Ported from test.rb: 'lazy: deep nesting + wide maps'.
TEST_CASE("lazy: deep nesting and a wide map")
{
    std::string const deep = "\x81\x81\x81\x81\x81\x1b\x00\x00\x00\x00\x00\x00\x00\x2a"s;
    CHECK(value_at(at(at(at(at(at(lazy_of(deep), 0), 0), 0), 0), 0)) == V(42));
    std::string const w =
        "\xb8\x64\x65key_0\x1b\x00\x00\x00\x00\x00\x00\x00\x00"
        "\x65key_1\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x65key_2"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x02\x65key_3\x1b\x00\x00\x00\x00\x00\x00\x00\x03"
        "\x65key_4\x1b\x00\x00\x00\x00\x00\x00\x00\x04\x65key_5"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x05\x65key_6\x1b\x00\x00\x00\x00\x00\x00\x00\x06"
        "\x65key_7\x1b\x00\x00\x00\x00\x00\x00\x00\x07\x65key_8"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x08\x65key_9\x1b\x00\x00\x00\x00\x00\x00\x00\x09"
        "\x66key_10\x1b\x00\x00\x00\x00\x00\x00\x00\x0a\x66key_11"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x0b\x66key_12\x1b\x00\x00\x00\x00\x00\x00\x00\x0c"
        "\x66key_13\x1b\x00\x00\x00\x00\x00\x00\x00\x0d\x66key_14"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x0e\x66key_15\x1b\x00\x00\x00\x00\x00\x00\x00\x0f"
        "\x66key_16\x1b\x00\x00\x00\x00\x00\x00\x00\x10\x66key_17"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x11\x66key_18\x1b\x00\x00\x00\x00\x00\x00\x00\x12"
        "\x66key_19\x1b\x00\x00\x00\x00\x00\x00\x00\x13\x66key_20"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x14\x66key_21\x1b\x00\x00\x00\x00\x00\x00\x00\x15"
        "\x66key_22\x1b\x00\x00\x00\x00\x00\x00\x00\x16\x66key_23"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x17\x66key_24\x1b\x00\x00\x00\x00\x00\x00\x00\x18"
        "\x66key_25\x1b\x00\x00\x00\x00\x00\x00\x00\x19\x66key_26"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x1a\x66key_27\x1b\x00\x00\x00\x00\x00\x00\x00\x1b"
        "\x66key_28\x1b\x00\x00\x00\x00\x00\x00\x00\x1c\x66key_29"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x1d\x66key_30\x1b\x00\x00\x00\x00\x00\x00\x00\x1e"
        "\x66key_31\x1b\x00\x00\x00\x00\x00\x00\x00\x1f\x66key_32"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x20\x66key_33\x1b\x00\x00\x00\x00\x00\x00\x00\x21"
        "\x66key_34\x1b\x00\x00\x00\x00\x00\x00\x00\x22\x66key_35"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x23\x66key_36\x1b\x00\x00\x00\x00\x00\x00\x00\x24"
        "\x66key_37\x1b\x00\x00\x00\x00\x00\x00\x00\x25\x66key_38"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x26\x66key_39\x1b\x00\x00\x00\x00\x00\x00\x00\x27"
        "\x66key_40\x1b\x00\x00\x00\x00\x00\x00\x00\x28\x66key_41"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x29\x66key_42\x1b\x00\x00\x00\x00\x00\x00\x00\x2a"
        "\x66key_43\x1b\x00\x00\x00\x00\x00\x00\x00\x2b\x66key_44"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x2c\x66key_45\x1b\x00\x00\x00\x00\x00\x00\x00\x2d"
        "\x66key_46\x1b\x00\x00\x00\x00\x00\x00\x00\x2e\x66key_47"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x2f\x66key_48\x1b\x00\x00\x00\x00\x00\x00\x00\x30"
        "\x66key_49\x1b\x00\x00\x00\x00\x00\x00\x00\x31\x66key_50"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x32\x66key_51\x1b\x00\x00\x00\x00\x00\x00\x00\x33"
        "\x66key_52\x1b\x00\x00\x00\x00\x00\x00\x00\x34\x66key_53"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x35\x66key_54\x1b\x00\x00\x00\x00\x00\x00\x00\x36"
        "\x66key_55\x1b\x00\x00\x00\x00\x00\x00\x00\x37\x66key_56"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x38\x66key_57\x1b\x00\x00\x00\x00\x00\x00\x00\x39"
        "\x66key_58\x1b\x00\x00\x00\x00\x00\x00\x00\x3a\x66key_59"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x3b\x66key_60\x1b\x00\x00\x00\x00\x00\x00\x00\x3c"
        "\x66key_61\x1b\x00\x00\x00\x00\x00\x00\x00\x3d\x66key_62"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x3e\x66key_63\x1b\x00\x00\x00\x00\x00\x00\x00\x3f"
        "\x66key_64\x1b\x00\x00\x00\x00\x00\x00\x00\x40\x66key_65"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x41\x66key_66\x1b\x00\x00\x00\x00\x00\x00\x00\x42"
        "\x66key_67\x1b\x00\x00\x00\x00\x00\x00\x00\x43\x66key_68"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x44\x66key_69\x1b\x00\x00\x00\x00\x00\x00\x00\x45"
        "\x66key_70\x1b\x00\x00\x00\x00\x00\x00\x00\x46\x66key_71"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x47\x66key_72\x1b\x00\x00\x00\x00\x00\x00\x00\x48"
        "\x66key_73\x1b\x00\x00\x00\x00\x00\x00\x00\x49\x66key_74"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x4a\x66key_75\x1b\x00\x00\x00\x00\x00\x00\x00\x4b"
        "\x66key_76\x1b\x00\x00\x00\x00\x00\x00\x00\x4c\x66key_77"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x4d\x66key_78\x1b\x00\x00\x00\x00\x00\x00\x00\x4e"
        "\x66key_79\x1b\x00\x00\x00\x00\x00\x00\x00\x4f\x66key_80"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x50\x66key_81\x1b\x00\x00\x00\x00\x00\x00\x00\x51"
        "\x66key_82\x1b\x00\x00\x00\x00\x00\x00\x00\x52\x66key_83"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x53\x66key_84\x1b\x00\x00\x00\x00\x00\x00\x00\x54"
        "\x66key_85\x1b\x00\x00\x00\x00\x00\x00\x00\x55\x66key_86"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x56\x66key_87\x1b\x00\x00\x00\x00\x00\x00\x00\x57"
        "\x66key_88\x1b\x00\x00\x00\x00\x00\x00\x00\x58\x66key_89"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x59\x66key_90\x1b\x00\x00\x00\x00\x00\x00\x00\x5a"
        "\x66key_91\x1b\x00\x00\x00\x00\x00\x00\x00\x5b\x66key_92"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x5c\x66key_93\x1b\x00\x00\x00\x00\x00\x00\x00\x5d"
        "\x66key_94\x1b\x00\x00\x00\x00\x00\x00\x00\x5e\x66key_95"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x5f\x66key_96\x1b\x00\x00\x00\x00\x00\x00\x00\x60"
        "\x66key_97\x1b\x00\x00\x00\x00\x00\x00\x00\x61\x66key_98"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x62\x66key_99\x1b\x00\x00\x00\x00\x00\x00\x00\x63"s;
    CHECK(value_at(at_key(lazy_of(w), "key_0")) == V(0));
    CHECK(value_at(at_key(lazy_of(w), "key_50")) == V(50));
    CHECK(value_at(at_key(lazy_of(w), "key_99")) == V(99));
}

// Ported from test.rb: 'lazy: dig — missing keys return nil, negative array indices work'. dig maps to a chain of at. A
// miss is an error value. The application makes nil of it. at takes a std::size_t, as std::vector::at does, so an
// application counts a negative index from size(). A path keeps the negative index of RFC 9535.
TEST_CASE("lazy: negative indices and misses")
{
    std::string const h =
        "\xa2\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x61" "b"
        "\xa1\x61" "c\x1b\x00\x00\x00\x00\x00\x00\x00\x2a"s;
    auto const missing = lazy_of(h).at("missing");
    CHECK_EQ(missing.error(), error::key_not_found);
    CHECK(value_at(at_key(at_key(lazy_of(h), "b"), "c")) == V(42));
    std::string const a =
        "\x85\x1b\x00\x00\x00\x00\x00\x00\x00\x0a\x1b\x00\x00\x00\x00\x00\x00\x00\x14"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x1e\x1b\x00\x00\x00\x00\x00\x00\x00\x28"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x32"s;
    cbor::lazy const l = lazy_of(a);
    auto const count = l.size();
    CHECK(value_at(at(l, static_cast<std::size_t>(*count - 1))) == V(50));
    auto const count_2 = l.size();
    CHECK(value_at(at(l, static_cast<std::size_t>(*count_2 - 5))) == V(10));
    CHECK_EQ(cbor::at_path<"$[-1]", std::uint64_t>(a), 50u);
    CHECK_EQ(cbor::at_path<"$[-5]", std::uint64_t>(a), 10u);
    CHECK_EQ(cbor::at_path<"$[-99]", std::uint64_t>(a), std::unexpected(error::index_out_of_bounds));
}

// RFC 9535 2.3.3.2: an index i selects the element Normalize(i, len). Only an index in 0 to len - 1 after the
// normalization selects an element. lazy::at counts from 0 as std::vector::at does. A path also takes a negative index.
// Both are checked for each index around each small length, and at the ends of the index range of I-JSON (RFC 9535 2.1).
// So that no index selects an element outside the array.
TEST_CASE("lazy: at and a path index select the element that Normalize of RFC 9535 gives")
{
    constexpr std::int64_t largest_index = (std::int64_t{1} << 53) - 1;
    std::vector<std::int64_t> indexes{-largest_index, largest_index};
    for (std::int64_t i = -6; i <= 6; ++i)
        indexes.push_back(i);
    for (std::uint8_t length = 0; length <= 4; ++length) {
        std::string document(1, static_cast<char>(0x80 | length));
        for (std::uint8_t element = 0; element < length; ++element)
            document += static_cast<char>(element);
        cbor::lazy const l = lazy_of(document);
        for (std::int64_t const index : indexes) {
            CAPTURE(length);
            CAPTURE(index);
            std::int64_t const normalized = index >= 0 ? index : length + index;
            bool const selects = normalized >= 0 && normalized < length;
            auto const q = cbor::path::compile<cbor::lazy>("$[" + std::to_string(index) + "]");
            REQUIRE(q.has_value());
            auto const by_path = l.at_path(*q);
            if (selects)
                CHECK(by_path->get<std::int64_t>() == normalized);
            else
                CHECK_EQ(by_path.error(), error::index_out_of_bounds);
            if (!std::in_range<std::size_t>(index))
                continue;
            auto const by_at = l.at(static_cast<std::size_t>(index));
            if (selects)
                CHECK(by_at->get<std::int64_t>() == normalized);
            else
                CHECK_EQ(by_at.error(), error::index_out_of_bounds);
        }
    }
}

// Ported from test.rb: 'lazy: can still navigate child lazies after calling .value on parent'.
TEST_CASE("lazy: a value of the parent does not change the children")
{
    std::string const doc = "\xa1\x61" "a\xa1\x61" "b\x1b\x00\x00\x00\x00\x00\x00\x00\x2a"s;
    CHECK(value_at(lazy_of(doc)) == M("a"s, M("b"s, 42)));
    CHECK(value_at(at_key(at_key(lazy_of(doc), "a"), "b")) == V(42));
}

// Ported from test.rb: 'lazy: random-access stress'. A fixed seed, so a failure repeats.
TEST_CASE("lazy: random access")
{
    constexpr int status_count = 50;
    constexpr int random_reads = 200;
    std::string const doc =
        "\xa1\x68statuses\x98\x32\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x01"
        "\x63txt\x64msg1\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x63txt\x64msg2\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x03"
        "\x63txt\x64msg3\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x04"
        "\x63txt\x64msg4\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x05"
        "\x63txt\x64msg5\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x06"
        "\x63txt\x64msg6\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x07"
        "\x63txt\x64msg7\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x08"
        "\x63txt\x64msg8\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x09"
        "\x63txt\x64msg9\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x0a"
        "\x63txt\x65msg10\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x0b"
        "\x63txt\x65msg11\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x0c"
        "\x63txt\x65msg12\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x0d"
        "\x63txt\x65msg13\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x0e"
        "\x63txt\x65msg14\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x0f"
        "\x63txt\x65msg15\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x10"
        "\x63txt\x65msg16\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x11"
        "\x63txt\x65msg17\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x12"
        "\x63txt\x65msg18\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x13"
        "\x63txt\x65msg19\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x14"
        "\x63txt\x65msg20\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x15"
        "\x63txt\x65msg21\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x16"
        "\x63txt\x65msg22\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x17"
        "\x63txt\x65msg23\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x18"
        "\x63txt\x65msg24\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x19"
        "\x63txt\x65msg25\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x1a"
        "\x63txt\x65msg26\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x1b"
        "\x63txt\x65msg27\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x1c"
        "\x63txt\x65msg28\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x1d"
        "\x63txt\x65msg29\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x1e"
        "\x63txt\x65msg30\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x1f"
        "\x63txt\x65msg31\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x20"
        "\x63txt\x65msg32\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x21"
        "\x63txt\x65msg33\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x22"
        "\x63txt\x65msg34\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x23"
        "\x63txt\x65msg35\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x24"
        "\x63txt\x65msg36\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x25"
        "\x63txt\x65msg37\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x26"
        "\x63txt\x65msg38\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x27"
        "\x63txt\x65msg39\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x28"
        "\x63txt\x65msg40\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x29"
        "\x63txt\x65msg41\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x2a"
        "\x63txt\x65msg42\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x2b"
        "\x63txt\x65msg43\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x2c"
        "\x63txt\x65msg44\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x2d"
        "\x63txt\x65msg45\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x2e"
        "\x63txt\x65msg46\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x2f"
        "\x63txt\x65msg47\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x30"
        "\x63txt\x65msg48\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x31"
        "\x63txt\x65msg49\xa2\x62id\x1b\x00\x00\x00\x00\x00\x00\x00\x32"
        "\x63txt\x65msg50"s;
    std::mt19937 rng(1);
    for (int n = 0; n < random_reads; ++n) {
        std::size_t const i = rng() % status_count;
        CHECK(value_at(at_key(at(at_key(lazy_of(doc), "statuses"), i), "txt")) == V("msg" + std::to_string(i + 1)));
    }
}

// Ported from test.rb: 'lazy: skip_cbor truncation raises RangeError'.
TEST_CASE("lazy: a truncated item before the target")
{
    std::string const doc = "\x82\x4a\x01\x02\x03\x18\x2a"s;
    auto const at_1 = lazy_of(doc).at(1);
    CHECK_EQ(at_1.error(), error::too_little_data);
}

// Ported from test.rb: 'lazy: huge aref index handled cleanly'.
TEST_CASE("lazy: a huge index")
{
    std::string const doc =
        "\x83\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s;
    auto const found = lazy_of(doc).at(0x7fffffff);
    CHECK_EQ(found.error(), error::index_out_of_bounds);
}

// The fuzz corpus found this. A reference inside the mark it names, d8 1c d8 1d 00, once led the navigation back to
// itself without end. A lazy now reads both as plain tags, so the step reaches the integer 0, which has no element.
TEST_CASE("lazy: a reference inside its own mark is a plain tag")
{
    std::string const doc = "\xd8\x1c\xd8\x1d\x00"s;
    auto const at_0 = lazy_of(doc).at(0);
    CHECK_EQ(at_0.error(), error::not_indexable);
    CHECK((test::make_value_from_item(lazy_of(doc)) == V(tagged{28, V(tagged{29, V(0)})})));
}

// Found by the fuzz corpus: a map that claims about 7.7 * 10^18 pairs. The count is larger than the bytes left, so
// the lookup gives too_little_data before it reads a key, by owner decision.
TEST_CASE("lazy: a value inside a huge claimed map")
{
    std::string const doc = "\xbb\x6a\xc9\xfb\x32\xf6\xd8\xd8\x27\x61\x61\x19\x00\x00"s;
    auto const a = lazy_of(doc).at("a");
    CHECK_EQ(a.error(), error::too_little_data);
}

// Found by the fuzzer: [28(28(29(0))), ...] once led from the reference through two marks back to the same
// reference. A lazy now passes the three tags to the integer 0, which has no element.
TEST_CASE("lazy: a chain of marks over a reference is a chain of plain tags")
{
    std::string const doc = "\x82\xd8\x1c\xd8\x1c\xd8\x1d\x00\x00"s;
    auto const element = lazy_of(doc).at(0);
    REQUIRE(element.has_value());
    auto const at_0 = element->at(0);
    CHECK_EQ(at_0.error(), error::not_indexable);
}

namespace
{

std::vector<value> elements_of(std::string const &document)
{
    auto const elements = lazy_of(document).elements();
    REQUIRE(elements.has_value());
    std::vector<value> values;
    for (auto const element : *elements) {
        REQUIRE(element.has_value());
        values.push_back(value_at(*element));
    }
    return values;
}

} // namespace

// The elements of an array come in wire order, each as a view of its own.
TEST_CASE("lazy: the elements of an array")
{
    CHECK(elements_of(
        "\x83\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x61" "a\x81"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x02"s) == std::vector<value>{V(1), V("a"s), A(2)});
    CHECK(elements_of("\x80"s).empty());
}

// A mark around the array is passed, as at passes it.
TEST_CASE("lazy: the elements of a marked array")
{
    CHECK(elements_of("\xd8\x1c\x82\x01\x02"s) == std::vector<value>{V(1), V(2)});
}

// The entries of a map come in wire order, each as a pair of key and value.
TEST_CASE("lazy: the entries of a map")
{
    auto const entries = lazy_of(
        "\xa2\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x61" "b"s).entries();
    REQUIRE(entries.has_value());
    std::vector<value> keys;
    std::vector<value> values;
    for (auto const entry : *entries) {
        REQUIRE(entry.has_value());
        keys.push_back(value_at(entry->first));
        values.push_back(value_at(entry->second));
    }
    CHECK(keys == std::vector<value>{V("a"s), V(2)});
    CHECK(values == std::vector<value>{V(1), V("b"s)});
}

// Only an array has elements and only a map has entries.
TEST_CASE("lazy: elements and entries of the wrong kind")
{
    CHECK_EQ(lazy_of("\xa1\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01"s).elements(), std::unexpected(error::not_indexable));
    CHECK_EQ(lazy_of("\x81\x1b\x00\x00\x00\x00\x00\x00\x00\x01"s).entries(), std::unexpected(error::not_indexable));
    CHECK_EQ(lazy_of("\x1b\x00\x00\x00\x00\x00\x00\x00\x01"s).elements(), std::unexpected(error::not_indexable));
}

// The standard algorithms and views take entries and elements as they take any standard view. Each concept that the two
// types claim is checked here at compile time. The iterators are forward iterators. The ranges are views, sized ranges
// and borrowed ranges. An iterator outlives the range.
TEST_CASE("lazy: entries and elements model the standard concepts they claim")
{
    CHECK((std::forward_iterator<cbor::lazy_entries::iterator>));
    CHECK((std::forward_iterator<cbor::lazy_elements::iterator>));
    CHECK((std::sentinel_for<std::default_sentinel_t, cbor::lazy_entries::iterator>));
    CHECK((std::sentinel_for<std::default_sentinel_t, cbor::lazy_elements::iterator>));
    CHECK((std::ranges::forward_range<cbor::lazy_entries>));
    CHECK((std::ranges::forward_range<cbor::lazy_elements>));
    CHECK((std::ranges::view<cbor::lazy_entries>));
    CHECK((std::ranges::view<cbor::lazy_elements>));
    CHECK((std::ranges::sized_range<cbor::lazy_entries>));
    CHECK((std::ranges::sized_range<cbor::lazy_elements>));
    CHECK((std::ranges::borrowed_range<cbor::lazy_entries>));
    CHECK((std::ranges::borrowed_range<cbor::lazy_elements>));
    CHECK((!std::ranges::bidirectional_range<cbor::lazy_entries>));
    CHECK((!std::ranges::common_range<cbor::lazy_elements>));
    CHECK((!std::ranges::common_range<cbor::lazy_entries>));
}

// The end of entries and elements is a sentinel, so a range-for and the std::ranges algorithms take them as they are.
// Code that needs one type for begin and end, such as the constructor of std::vector from two iterators, takes them
// through std::views::common, as the standard library gives it for any view whose end is a sentinel.
TEST_CASE("lazy: std::views::common gives a common range of entries and elements")
{
    auto const elements = lazy_of_edn("[1, 2, 3]").elements();
    REQUIRE(elements.has_value());
    auto const common_elements = *elements | std::views::common;
    CHECK((std::ranges::common_range<decltype(common_elements)>));
    std::vector<cbor::result<cbor::lazy>> const values(common_elements.begin(), common_elements.end());
    REQUIRE_EQ(values.size(), 3u);
    CHECK_EQ(values[2]->get<int>(), 3);
    auto const entries = lazy_of_edn(R"({"a": 1})").entries();
    REQUIRE(entries.has_value());
    auto const common_entries = *entries | std::views::common;
    CHECK((std::ranges::common_range<decltype(common_entries)>));
    std::vector<cbor::result<std::pair<cbor::lazy, cbor::lazy>>> const pairs(common_entries.begin(),
                                                                            common_entries.end());
    REQUIRE_EQ(pairs.size(), 1u);
    CHECK_EQ(pairs[0]->second.get<int>(), 1);
}

namespace
{

template <class R>
concept front_reads = requires(R const &r) { r.front(); };

} // namespace

// size and empty come from the count in the head. Read no element. front is not there: on an empty range it would read
// the byte after the array.
TEST_CASE("lazy: size and empty of entries and elements")
{
    auto const entries = lazy_of(
        "\xa2\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x61" "b"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x02"s).entries();
    REQUIRE(entries.has_value());
    CHECK_EQ(entries->size(), 2u);
    CHECK_EQ(std::ranges::size(*entries), 2u);
    CHECK_FALSE(entries->empty());
    CHECK(static_cast<bool>(*entries));
    auto const none = lazy_of("\x80"s).elements();
    REQUIRE(none.has_value());
    CHECK_EQ(none->size(), 0u);
    CHECK(none->empty());
    CHECK_FALSE(static_cast<bool>(*none));
    CHECK(none->begin() == none->end());
    CHECK((!front_reads<cbor::lazy_elements>));
    CHECK((!front_reads<cbor::lazy_entries>));
}

// std::views::take and std::views::drop work on elements and entries as on any forward view. An iterator that
// std::ranges::find_if gives stays valid after the range is gone (borrowed_range).
TEST_CASE("lazy: std::views::take, std::views::drop and find_if over entries and elements")
{
    auto const elements = lazy_of(
        "\x84\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x03\x1b\x00\x00\x00\x00\x00\x00\x00\x04"s).elements();
    REQUIRE(elements.has_value());
    std::vector<value> taken;
    for (auto const element : *elements | std::views::take(2))
        taken.push_back(value_at(*element));
    CHECK(taken == std::vector<value>{V(1), V(2)});
    std::vector<value> dropped;
    for (auto const element : *elements | std::views::drop(3))
        dropped.push_back(value_at(*element));
    CHECK(dropped == std::vector<value>{V(4)});
    CHECK_EQ(std::ranges::size(*elements | std::views::drop(1)), 3u);

    cbor::lazy_entries::iterator found;
    {
        cbor::lazy const map = lazy_of(
            "\xa3\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01"
            "\x61" "b\x1b\x00\x00\x00\x00\x00\x00\x00\x02\x61" "c"
            "\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s);
        auto const entries = map.entries();
        found = std::ranges::find_if(*entries, [](auto const &entry) {
            return entry.has_value() && value_at(entry->second) == V(2);
        });
    }
    REQUIRE(found != std::default_sentinel);
    auto const b = *found;
    CHECK(value_at(b->first) == V("b"s));
    std::vector<value> rest;
    for (auto const entry : std::ranges::subrange(found, std::default_sentinel) | std::views::drop(1))
        rest.push_back(value_at(entry->first));
    CHECK(rest == std::vector<value>{V("c"s)});
}

// A forward iterator can be copied and walked twice, and a copy that has not moved stays equal to
// the place it was copied from.
TEST_CASE("lazy: a copy of an entries iterator walks the same pairs")
{
    auto const entries = lazy_of(
        "\xa2\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x61" "b"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x02"s).entries();
    REQUIRE(entries.has_value());
    auto first = entries->begin();
    auto const copy = first;
    CHECK(first == copy);
    auto const before = first++;
    CHECK(before == copy);
    CHECK(first != copy);
    auto const at_first = *first;
    CHECK(value_at(at_first->first) == V("b"s));
    auto const at_copy = *copy;
    CHECK(value_at(at_copy->first) == V("a"s));
    CHECK(cbor::lazy_entries::iterator{} == cbor::lazy_entries::iterator{});
}

// The std::ranges algorithms walk the entries and the elements.
TEST_CASE("lazy: std::ranges algorithms over entries and elements")
{
    auto const entries = lazy_of(
        "\xa3\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x61" "b\x61" "c\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s).entries();
    REQUIRE(entries.has_value());
    CHECK_EQ(std::ranges::distance(*entries), 3);
    auto const found = std::ranges::find_if(*entries, [](auto const &entry) {
        return entry.has_value() && value_at(entry->first) == V(2);
    });
    REQUIRE(found != entries->end());
    auto const pair = *found;
    CHECK(value_at(pair->second) == V("b"s));
    CHECK_EQ(std::ranges::count_if(*entries, [](auto const &entry) {
                 return entry.has_value() && entry->first.template get<std::string_view>().has_value();
             }),
             2);

    auto const elements = lazy_of(
        "\x83\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s).elements();
    REQUIRE(elements.has_value());
    CHECK_EQ(std::ranges::distance(*elements), 3);
    CHECK(std::ranges::all_of(*elements, [](auto const &element) { return element.has_value(); }));
    auto const two = std::ranges::find_if(*elements, [](auto const &element) { return value_at(*element) == V(2); });
    REQUIRE(two != elements->end());
    auto const next = std::ranges::next(two);
    auto const three = *next;
    CHECK(value_at(*three) == V(3));
}

// at gives the value of the pair with the key, for a text key and for an integer key of either sign.
TEST_CASE("lazy: at gives the value of a present key")
{
    cbor::lazy const l = lazy_of("\xa4\x61" "a\x01\x21\x65" "minus\x07\x65" "seven\x61" "b\x02"s);
    auto const b = l.at("b");
    CHECK(value_at(*b) == V(2));
    auto const at_7 = l.at(7);
    CHECK(value_at(*at_7) == V("seven"s));
    auto const at_minus_2 = l.at(-2);
    CHECK(value_at(*at_minus_2) == V("minus"s));
    auto const a = lazy_of("\xa0"s).at("a");
    CHECK_EQ(a.error(), error::key_not_found);
}

// On an array an integer is an index, so at(0) gives the first element and not an error. A scalar has no keys and no
// elements.
TEST_CASE("lazy: an integer on an array and a key on a scalar")
{
    auto const at_0 = lazy_of_edn("[1]").at(0);
    CHECK(value_at(*at_0) == V(1));
    auto const a = lazy_of("\x1b\x00\x00\x00\x00\x00\x00\x00\x01"s).at("a");
    CHECK_EQ(a.error(), error::not_indexable);
}

// A key under tag 29 is a tag and no text key.
TEST_CASE("lazy: at does not resolve a tag 29 key")
{
    cbor::lazy const l = lazy_of("\xa2\x61" "a\xd8\x1c\x61k\xd8\x1d\x00\x02"s);
    auto const k = l.at("k");
    CHECK_EQ(k.error(), error::key_not_found);
}

// A truncated map gives its error from at for a key after the cut, and the value for a key before it.
TEST_CASE("lazy: at in a truncated map gives the error")
{
    cbor::lazy const l = lazy_of("\xa2\x61" "a\x01\x61"s);
    auto const z = l.at("z");
    CHECK_EQ(z.error(), error::too_little_data);
    CHECK(value_at(at_key(l, "a")) == V(1));
}

// An element iterator holds its position too. std::ranges::next with the end as bound steps n elements from it and stops
// at the end. Std::ranges::find_if over [begin, from) searches the part before it.
TEST_CASE("lazy: an element iterator steps on and searches back with std::ranges")
{
    auto const elements = lazy_of(
        "\x84\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x03\x1b\x00\x00\x00\x00\x00\x00\x00\x04"s).elements();
    REQUIRE(elements.has_value());
    auto const two = std::ranges::next(elements->begin(), 1, std::default_sentinel);
    auto const four = std::ranges::next(two, 2, std::default_sentinel);
    auto const at_two = *two;
    CHECK(value_at(*at_two) == V(2));
    auto const at_four = *four;
    CHECK(value_at(*at_four) == V(4));
    CHECK(std::ranges::next(four, 5, std::default_sentinel) == std::default_sentinel);
    auto const one = std::ranges::find_if(elements->begin(), four, [](auto const &e) { return value_at(*e) == V(1); });
    REQUIRE(one != four);
    auto const at_one = *one;
    CHECK(value_at(*at_one) == V(1));
    auto const missing = std::ranges::find_if(elements->begin(), two, [](auto const &e) { return value_at(*e) == V(3); });
    CHECK(missing == two);
}

// The iterator holds the owner of the encoded item. A step from it after the lazy and the string are gone
// reads memory that is alive; ASan checks it.
TEST_CASE("lazy: an entry iterator outlives the lazy that gave it")
{
    std::optional<cbor::lazy_entries::iterator> kept;
    {
        std::string message =
            "\xa3\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01"
            "\x61" "b\x1b\x00\x00\x00\x00\x00\x00\x00\x02\x61" "c"
            "\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s;
        auto const l = cbor::lazy::adopt(std::move(message));
        REQUIRE(l.has_value());
        auto const entries = l->entries();
        kept = entries->begin();
    }
    auto const c = std::ranges::next(*kept, 2, std::default_sentinel);
    REQUIRE(c != std::default_sentinel);
    auto const pair = *c;
    CHECK(value_at(pair->second) == V(3));
}

// decode reads nothing ahead, so a step finds a truncated element. The step gives the error once and
// the walk ends after it.
TEST_CASE("lazy: a truncated element ends the walk with its error")
{
    auto const elements = lazy_of("\x83\x01\x62\x61"s).elements();
    REQUIRE(elements.has_value());
    std::vector<cbor::result<cbor::lazy>> steps;
    for (auto const step : *elements)
        steps.push_back(step);
    REQUIRE(steps.size() == 3);
    CHECK(steps.at(0).has_value());
    CHECK(steps.at(1).has_value());
    CHECK_EQ(steps.at(2).error(), error::too_little_data);
}

namespace
{

template <class T>
auto get(std::string const &document)
{
    return lazy_of(document).get<T>();
}

} // namespace

// The integers of RFC 8949 Appendix A, read with get.
TEST_CASE("lazy: get reads an integer")
{
    CHECK_EQ(*get<std::uint64_t>("\x00"s), 0u);
    CHECK_EQ(*get<std::uint64_t>("\x1b\xff\xff\xff\xff\xff\xff\xff\xff"s), 18446744073709551615u);
    CHECK_EQ(*get<std::int64_t>("\x20"s), -1);
    CHECK_EQ(*get<std::int64_t>("\x39\x03\xe7"s), -1000);
    CHECK_EQ(*get<std::int64_t>("\x3b\x7f\xff\xff\xff\xff\xff\xff\xff"s),
             std::numeric_limits<std::int64_t>::min());
    CHECK_EQ(*get<std::uint64_t>("\xc2\x42\x01\x00"s), 256u);
    CHECK_EQ(*get<std::int64_t>("\xc3\x41\x01"s), -2);
    CHECK_EQ(*get<std::uint64_t>("\xd8\x1c\x05"s), 5u);
}

// A number that the type cannot hold is out of range; anything that is not a number has the wrong type.
TEST_CASE("lazy: get refuses an integer it cannot hold")
{
    auto const read = get<std::uint64_t>("\xc2\x49\x01\x00\x00\x00\x00\x00\x00\x00\x00"s);
    CHECK_EQ(read.error(),
             error::number_out_of_range);
    auto const read_2 = get<std::uint64_t>("\x61\x61"s);
    CHECK_EQ(read_2.error(), error::incorrect_type);
    auto const read_3 = get<std::uint64_t>("\xf9\x3c\x00"s);
    CHECK_EQ(read_3.error(), error::incorrect_type);
}

// Floats of the three widths of Appendix A. An integer is a double where the double holds it exactly (owner,
// 2026-10-10): IEEE 754 binary64 has 53 bits of significand. So an integer is exact when its bits fit in 53 bits. The
// bits count from the highest set bit to the lowest set bit. The values -2^63 and -2^64 are exact. The values 2^53 + 1
// and -2^63 + 1 need 54 and 63 bits. The value -(2^53 + 2) is exact. Its argument 2^53 + 1 is not, so the conversion
// must not round the argument first.
TEST_CASE("lazy: get reads a float")
{
    CHECK_EQ(*get<double>("\xf9\x3c\x00"s), 1.0);
    CHECK_EQ(*get<double>("\xfa\x47\xc3\x50\x00"s), 100000.0);
    CHECK_EQ(*get<double>("\xfb\x3f\xf1\x99\x99\x99\x99\x99\x9a"s), 1.1);
    CHECK_EQ(*get<double>("\x01"s), 1.0);
    CHECK_EQ(*get<double>("\x3b\x00\x1f\xff\xff\xff\xff\xff\xff"s), -0x1p53);
    auto const read_6 = get<double>("\x1b\x00\x20\x00\x00\x00\x00\x00\x01"s);
    CHECK_EQ(read_6.error(), error::number_out_of_range);
    CHECK_EQ(*get<double>("\x00"s), 0.0);
    CHECK_EQ(*get<double>("\x1b\x10\x00\x00\x00\x00\x00\x00\x00"s), 0x1p60);
    CHECK_EQ(*get<double>("\x3b\x00\x20\x00\x00\x00\x00\x00\x01"s), -(0x1p53 + 2));
    auto const read_10 = get<double>("\x1b\xff\xff\xff\xff\xff\xff\xff\xff"s);
    CHECK_EQ(read_10.error(), error::number_out_of_range);
    CHECK_EQ(*get<double>("\x3b\x7f\xff\xff\xff\xff\xff\xff\xff"s), -0x1p63);
    auto const read_12 = get<double>("\x3b\x7f\xff\xff\xff\xff\xff\xff\xfe"s);
    CHECK_EQ(read_12.error(), error::number_out_of_range);
    CHECK_EQ(*get<double>("\x3b\xff\xff\xff\xff\xff\xff\xff\xff"s), -0x1p64);
    CHECK_EQ(*get<double>("\xc3\x48\x7f\xff\xff\xff\xff\xff\xff\xff"s), -0x1p63);
    CHECK_EQ(*get<double>("\xc3\x48\xff\xff\xff\xff\xff\xff\xff\xff"s), -0x1p64);
    auto const read_16 = get<double>("\xf5"s);
    CHECK_EQ(read_16.error(), error::incorrect_type);
}

// The simple values false, true and null of Table 4.
TEST_CASE("lazy: get reads a simple value")
{
    CHECK_EQ(*get<bool>("\xf4"s), false);
    CHECK_EQ(*get<bool>("\xf5"s), true);
    auto const read_3 = get<bool>("\xf6"s);
    CHECK_EQ(read_3.error(), error::incorrect_type);
    CHECK(get<std::nullptr_t>("\xf6"s).has_value());
    auto const read_4 = get<std::nullptr_t>("\xf7"s);
    CHECK_EQ(read_4.error(), error::incorrect_type);
}

// A text string and a byte string come as views into the top-level item, each only as its own type. The view holds the
// top-level item, so it stays valid after the lazy that gave it ends.
TEST_CASE("lazy: get reads a string as a view")
{
    auto const text = lazy_of("\x64IETF"s).get<std::string_view>();
    REQUIRE(text.has_value());
    CHECK_EQ(**text, "IETF"sv);
    auto const read = get<std::string_view>("\x44\x01\x02\x03\x04"s);
    CHECK_EQ(read.error(), error::incorrect_type);
    auto const four = lazy_of("\x44\x01\x02\x03\x04"s);
    auto const bytes = four.get<std::span<std::byte const>>();
    REQUIRE(bytes.has_value());
    CHECK(std::ranges::equal(**bytes, std::array{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}}));
    auto const read_2 = get<std::span<std::byte const>>("\x64IETF"s);
    CHECK_EQ(read_2.error(), error::incorrect_type);
    auto const read_3 = get<std::string_view>("\x62\x61"s);
    CHECK_EQ(read_3.error(), error::too_little_data);
}

// RFC 8746 Table 3: tags 64 to 87 carry a typed array in a byte string; 76 is reserved. The length
// is a multiple of the element size 1 << (f + ll) of Table 2.
TEST_CASE("lazy: get reads a typed array")
{
    auto const u8 = get<cbor::typed_array>("\xd8\x40\x43\x01\x02\x03"s);
    REQUIRE(u8.has_value());
    CHECK_EQ((*u8)->tag, 64u);
    CHECK_EQ((*u8)->bytes.size(), 3u);
    auto const u16 = get<cbor::typed_array>("\xd8\x41\x44\x00\x01\x00\x02"s);
    REQUIRE(u16.has_value());
    CHECK_EQ((*u16)->tag, 65u);
    CHECK_EQ((*u16)->bytes.size(), 4u);
    auto const f64 = get<cbor::typed_array>("\xd8\x56\x48\x00\x00\x00\x00\x00\x00\xf0\x3f"s);
    REQUIRE(f64.has_value());
    CHECK_EQ((*f64)->tag, 86u);
    auto const read = get<cbor::typed_array>("\xd8\x41\x43\x00\x01\x00"s);
    CHECK_EQ(read.error(), error::inadmissible_type_for_tag_content);
    auto const read_2 = get<cbor::typed_array>("\xd8\x4c\x41\x00"s);
    CHECK_EQ(read_2.error(), error::incorrect_type);
    auto const read_3 = get<cbor::typed_array>("\xd8\x3f\x41\x00"s);
    CHECK_EQ(read_3.error(), error::incorrect_type);
    auto const read_4 = get<cbor::typed_array>("\xd8\x40\x01"s);
    CHECK_EQ(read_4.error(), error::inadmissible_type_for_tag_content);
    auto const read_5 = get<cbor::typed_array>("\x43\x01\x02\x03"s);
    CHECK_EQ(read_5.error(), error::incorrect_type);
}

// RFC 8949 3.4.5.1: tag 24 carries an encoded data item in a byte string. The library never writes tag 24 by itself. So
// the application writes the tag and the bytes of the embedded item, and a view passes through the tag into it.
TEST_CASE("tag 24: an embedded item written by the application is read through")
{
    std::string const embedded =
        "\x82\x1b\x00\x00\x00\x00\x00\x00\x00\x02\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s;
    std::string const document = "\x82\x1b\x00\x00\x00\x00\x00\x00\x00\x01\xd8\x18\x53"s + embedded;
    auto const inner = lazy_of(document).at(1);
    REQUIRE(inner.has_value());
    auto const three = inner->at(1);
    REQUIRE(three.has_value());
    CHECK_EQ(*three->get<std::uint64_t>(), 3u);
    auto const read_2 = get<std::uint64_t>("\xd8\x18\x05"s);
    CHECK_EQ(read_2.error(), error::inadmissible_type_for_tag_content);
}

// A 29(0) inside an embedded data item is a plain tag over its index.
TEST_CASE("tag 24: a tag 29 inside an embedded data item is a plain tag")
{
    std::string const doc = "\x82\xd8\x1c\x07\xd8\x18\x47\x82\xd8\x1c\x09\xd8\x1d\x00"s;
    auto const embedded = lazy_of(doc).at(1);
    REQUIRE(embedded.has_value());
    auto const second = embedded->at(1);
    REQUIRE(second.has_value());
    CHECK_EQ(*second->get<std::uint64_t>(), 0u);
}

#ifdef CBOR_HAS_INT128
namespace
{

// RFC 8949 3.1: an unsigned integer has the value of its argument. A negative integer has the value -1 minus its
// argument. get<T> gives that value exactly when it lies in the range of T. Otherwise it gives number_out_of_range.
template <class T>
void get_is_exact_at_the_edges_of()
{
    constexpr std::uint64_t top = std::numeric_limits<std::uint64_t>::max();
    constexpr std::uint64_t edge = static_cast<std::uint64_t>(std::numeric_limits<T>::max());
    for (bool const negative_value : {false, true})
        for (std::uint64_t const argument :
             {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{2}, top - 1, top, edge - 1, edge, edge + 1}) {
            CAPTURE(negative_value);
            CAPTURE(argument);
            cbor::int128 const expected =
                negative_value ? -1 - cbor::int128{argument} : cbor::int128{argument};
            bool const fits = expected >= cbor::int128{std::numeric_limits<T>::min()} &&
                              expected <= cbor::int128{std::numeric_limits<T>::max()};
            auto const r =
                get<T>(negative_value ? test::write_integer_at_native_width(cbor::major_type::negative_integer, argument)
                                      : test::write_unsigned_at_native_width(argument));
            if (fits)
                CHECK(r == T(expected));
            else
                CHECK_EQ(r.error(), error::number_out_of_range);
        }
}

} // namespace

// The standard integer widths and signednesses are a finite set. So each member is checked at both ends of its range. It
// is also checked at both ends of the 64-bit argument. A range check that one width misses would change a value without
// an error.
TEST_CASE("lazy: get reads every integer width up to its edge")
{
    get_is_exact_at_the_edges_of<std::int8_t>();
    get_is_exact_at_the_edges_of<std::uint8_t>();
    get_is_exact_at_the_edges_of<std::int16_t>();
    get_is_exact_at_the_edges_of<std::uint16_t>();
    get_is_exact_at_the_edges_of<std::int32_t>();
    get_is_exact_at_the_edges_of<std::uint32_t>();
    get_is_exact_at_the_edges_of<std::int64_t>();
    get_is_exact_at_the_edges_of<std::uint64_t>();
}
#endif

// RFC 8949 3.4.3: the content of tags 2 and 3 is a byte string. RFC 8949 3.4.5.1: the content of tag 24 is a byte
// string. RFC 8746 2: the content of tags 64 to 87 is a byte string. Tag 76 is reserved, and the library reads it as a
// tag that it does not interpret. The registration of tag 29 (value-sharing) makes its content an unsigned integer. The
// rule table holds a row only for a tag that the library interprets (owner, 2026-10-13), so every other tag takes every
// major type. A lazy reads the content of tags 2, 3 and 24 when it reads the value; cbor::decode_cycles reads the
// content of tag 29, which cbor::decode passes as a tag; cbor::decode reads the content of the other tags. This test has two purposes. No content that these sections forbid may pass a reader that interprets
// the tag. No reader may refuse a tag that the library does not interpret.
TEST_CASE("lazy: the content of each tag for every major type")
{
    std::vector<std::uint64_t> tags;
    for (std::uint64_t tag = 0; tag <= 100; ++tag)
        tags.push_back(tag);
    tags.push_back(1113);
    tags.push_back(std::numeric_limits<std::uint64_t>::max());
    // RFC 8949 3: the head of a tag is the head of an unsigned integer. It has major type 6 in the three high bits. The
    // five bits of the additional information are below them.
    constexpr unsigned additional_information_bits = 5;
    constexpr auto tag_major_bits =
        static_cast<std::uint8_t>(std::to_underlying(cbor::major_type::tag) << additional_information_bits);
    for (std::uint64_t const tag : tags) {
        bool const byte_string_only =
            tag == 2 || tag == 3 || tag == 24 || (tag >= 64 && tag <= 87 && tag != 76);
        // 16 bytes are a whole number of elements of every typed array, and tag 24 embeds the one item 0.
        std::string const byte_string = tag == 24 ? "\x41\x00"s : "\x50"s + std::string(16, '\0');
        std::array<std::pair<cbor::major_type, std::string>, 8> const contents{{
            {cbor::major_type::unsigned_integer, "\x00"s},
            {cbor::major_type::negative_integer, "\x20"s},
            {cbor::major_type::byte_string, byte_string},
            {cbor::major_type::text_string, "\x60"s},
            {cbor::major_type::array, "\x80"s},
            {cbor::major_type::map, "\xa0"s},
            {cbor::major_type::tag, "\xc0\x00"s},
            {cbor::major_type::simple, "\xf6"s},
        }};
        for (auto const &[major, content] : contents) {
            CAPTURE(tag);
            CAPTURE(major);
            std::string tagged = test::write_unsigned_at_native_width(tag) + content;
            tagged[0] = static_cast<char>(static_cast<std::uint8_t>(tagged[0]) | tag_major_bits);
            bool admitted = true;
            if (byte_string_only)
                admitted = major == cbor::major_type::byte_string;
            else if (tag == 29)
                admitted = major == cbor::major_type::unsigned_integer;
            std::expected<void, error> read;
            if (tag == 2 || tag == 3 || tag == 24) {
                auto const value_read = get<std::int64_t>(tagged);
                if (!value_read)
                    read = std::unexpected(value_read.error());
            } else if (tag == 29) {
                auto const cycles = cbor::decode_cycles("\xd8\x1c\x81"s + tagged);
                if (!cycles)
                    read = std::unexpected(cycles.error());
                CHECK(cbor::decode("\x82\xd8\x1c\x00"s + tagged).has_value());
            } else {
                auto const tree = cbor::decode("\x82\xd8\x1c\x00"s + tagged);
                if (!tree)
                    read = std::unexpected(tree.error());
            }
            if (admitted)
                CHECK(read.has_value());
            else
                CHECK_EQ(read.error(), error::inadmissible_type_for_tag_content);
        }
    }
}

// RFC 8949 5.6: a byte string key and a text string key with the same bytes are two different keys. A lookup
// by text matches the text key only.
TEST_CASE("lazy: a byte string key is not the text key with the same bytes")
{
    auto const root = lazy_of("\xa2\x41\x61\x01\x61\x61\x02"s);
    auto const a = root.at("a");
    REQUIRE(a.has_value());
    CHECK_EQ(*a->get<std::uint64_t>(), 2u);
}

// A tag 29 before its mark is a plain tag, whatever navigation read first.
TEST_CASE("lazy: a reference forward to a mark is a plain tag")
{
    auto const root = lazy_of("\x82\xd8\x1d\x00\xd8\x1c\x05"s);
    auto const second = root.at(1);
    REQUIRE(second.has_value());
    CHECK_EQ(*second->get<std::uint64_t>(), 5u);
    auto const first = root.at(0);
    REQUIRE(first.has_value());
    CHECK((test::make_value_from_item(*first) == V(tagged{29, V(0)})));
}

namespace
{

struct buffer_owner {
    std::string bytes;
    bool *released;

    ~buffer_owner()
    {
        *released = true;
    }
};

} // namespace

// lazy::view reads bytes that a larger object holds, through a std::shared_ptr that aliases the bytes and shares the
// object. Each lazy that a step gives holds the object too, so the bytes live until the last lazy of the top-level
// item ends.
TEST_CASE("lazy: view of an aliasing owner holds the owner until the last lazy ends")
{
    bool released = false;
    std::optional<cbor::lazy> name;
    {
        auto const owner = std::make_shared<buffer_owner>("\xa1\x64user\xa1\x64name\x63" "ann"s, &released);
        auto const doc = cbor::lazy::view(owner, std::string_view(owner->bytes));
        REQUIRE(doc.has_value());
        auto const user = doc->at("user");
        auto const user_name = user.and_then([](cbor::lazy const &u) { return u.at("name"); });
        name.emplace(*user_name);
    }
    CHECK_FALSE(released);
    {
        auto const text = name->get<std::string_view>();
        REQUIRE(text.has_value());
        CHECK_EQ(**text, "ann"sv);
    }
    name.reset();
    CHECK(released);
}

// lazy::copy takes an rvalue std::string by move and copies nothing. Each step gives a std::expected, and_then gives it to the
// next step, so an error anywhere reaches the end of the chain.
TEST_CASE("lazy: copy, at and get as a chain")
{
    std::string bytes =
        "\xa1\x68statuses\x82\xa1\x64user\xa1\x64name\x63" "ann"
        "\xa1\x64user\xa1\x64name\x63" "bob"s;
    std::span<char const> const data(bytes);
    auto const adopted = cbor::lazy::adopt(std::move(bytes));
    cbor::lazy const doc = *adopted;
    auto const list = doc.at("statuses");
    auto const second = list.and_then([](cbor::lazy const &s) { return s.at(1); });
    auto const user = second.and_then([](cbor::lazy const &s) { return s.at("user"); });
    auto const user_name = user.and_then([](cbor::lazy const &u) { return u.at("name"); });
    auto const name = user_name.and_then([](cbor::lazy const &n) { return n.get<std::string_view>(); });
    REQUIRE(name.has_value());
    CHECK_EQ(**name, "bob"sv);
    CHECK_EQ(static_cast<void const *>(doc.encoded().data()), static_cast<void const *>(data.data()));
    auto const sixth = list.and_then([](cbor::lazy const &s) { return s.at(5); });
    auto const sixth_user = sixth.and_then([](cbor::lazy const &s) { return s.at("user"); });
    auto const missing = sixth_user.and_then([](cbor::lazy const &u) { return u.get<std::string_view>(); });
    REQUIRE_FALSE(missing.has_value());
    CHECK_EQ(missing.error(), error::index_out_of_bounds);
    auto const nope = doc.at("nope");
    CHECK_FALSE(nope.and_then([](cbor::lazy const &n) { return n.get<std::string_view>(); }).has_value());
    std::size_t count = 0;
    auto const elements = list->elements();
    auto const statuses = *elements;
    for (auto const e : statuses) {
        REQUIRE(e.has_value());
        ++count;
    }
    CHECK_EQ(count, 2u);
}

// The owner decided that a lazy reads tags 28 and 29 as plain tags. A key under either tag is a tag and matches no text
// key and no integer key. A tag 55799 before a key is still passed.
TEST_CASE("lazy: a key under tag 28 or tag 29 is a tag")
{
    auto const a = lazy_of("\xa1\xd8\x1c\x61\x61\x01"s).at("a");
    CHECK_EQ(a.error(), error::key_not_found);
    auto const at_7 = lazy_of("\xa1\xd8\x1c\x07\x03"s).at(7);
    CHECK_EQ(at_7.error(), error::key_not_found);
    auto const root = lazy_of("\x82\xd8\x1c\x61\x61\xa1\xd8\x1d\x00\x02"s);
    REQUIRE(root.at(0).has_value());
    auto const at_1 = root.at(1);
    auto const a_2 = at_1->at("a");
    CHECK_EQ(a_2.error(), error::key_not_found);
    auto const a_3 = lazy_of("\xa1\xd9\xd9\xf7\x61\x61\x01"s).at("a");
    CHECK_EQ(*a_3->get<std::uint64_t>(), 1u);
}

namespace
{

template <class R>
concept read_from_temporary = requires(R &&r) { *std::move(*r); };

} // namespace

// A view that get gives holds the bytes of the top-level item: it outlives the lazy and the owner that made it. It
// cannot be read through a temporary.
TEST_CASE("lazy: a view holds the top-level item")
{
    bool released = false;
    std::optional<cbor::ref<std::string_view>> view;
    {
        auto const owner = std::make_shared<buffer_owner>("\xa1\x64name\x63" "ann"s, &released);
        auto const doc = cbor::lazy::view(owner, std::string_view(owner->bytes));
        REQUIRE(doc.has_value());
        auto const at_name = doc->at("name");
        auto const name = at_name.and_then([](cbor::lazy const &n) { return n.get<std::string_view>(); });
        REQUIRE(name.has_value());
        view.emplace(*name);
    }
    CHECK_FALSE(released);
    CHECK_EQ(**view, "ann"sv);
    view.reset();
    CHECK(released);
    CHECK_FALSE(read_from_temporary<std::expected<cbor::ref<std::string_view>, cbor::error>>);
}

// [util.smartptr.shared] gives a std::shared_ptr four states: it owns an object or not (empty means it owns none), and
// it stores a pointer or not (null). Each state is built with a constructor of the standard. An owner that owns no
// object keeps nothing alive. So view with an owner and its bytes refuses exactly the two empty owners. view with an
// owner alone reads through the stored pointer. So it also refuses the owner that stores null. A string alone, owned or
// not, does not compile with view. Owner decision: no form takes bytes that nothing keeps alive. The test exists because
// each of these let a view outlive its bytes. A check of the stored pointer refused an owner that holds the bytes.
TEST_CASE("lazy: view checks that the owner holds an object")
{
    auto const bytes = std::make_shared<std::string const>("\xa1\x61\x61\x63xyz"s);
    auto const viewable = []<class S>(S &&) { return requires(S &&t) { cbor::lazy::view(std::forward<S>(t)); }; };
    CHECK_FALSE(viewable(std::string(*bytes)));
    CHECK_FALSE(viewable(*bytes));
    CHECK(viewable(bytes));
    struct owner_state {
        std::shared_ptr<std::string const> owner;
        bool empty;
        bool null;
    };
    std::string const elsewhere = "\x00"s;
    owner_state const states[] = {
        {std::shared_ptr<std::string const>{}, true, true},
        {std::shared_ptr<std::string const>(std::shared_ptr<std::string const>{}, &elsewhere), true, false},
        {std::shared_ptr<std::string const>(bytes, nullptr), false, true},
        {bytes, false, false},
    };
    for (owner_state const &s : states) {
        CAPTURE(s.empty);
        CAPTURE(s.null);
        std::shared_ptr<void const> const keeper = s.owner;
        if (s.empty)
            CHECK_THROWS_AS((void)cbor::lazy::view(keeper, std::string_view(*bytes)), std::logic_error);
        else
            CHECK(cbor::lazy::view(keeper, std::string_view(*bytes)).has_value());
        if (s.empty || s.null)
            CHECK_THROWS_AS((void)cbor::lazy::view(s.owner), std::logic_error);
        else
            CHECK(cbor::lazy::view(s.owner).has_value());
    }
    CHECK_THROWS_AS((void)cbor::lazy::view(nullptr, std::string_view(*bytes)), std::logic_error);
    auto const doc = cbor::lazy::view(bytes);
    REQUIRE(doc.has_value());
    auto const a = doc->at("a");
    auto const name = a.and_then([](cbor::lazy const &n) { return n.get<std::string_view>(); });
    REQUIRE(name.has_value());
    CHECK_EQ(**name, "xyz"sv);
}

// take moves a range that owns its bytes into the lazy, so nothing is copied. These ranges do not compile: a range that
// the caller still names, a const range, and a range that owns nothing. Each would either copy or dangle.
TEST_CASE("lazy::take: only an owning rvalue range compiles")
{
    auto const takeable = []<class S>(S &&) { return requires(S &&t) { cbor::lazy::adopt(std::forward<S>(t)); }; };
    std::string named = "\x78\x20"s + std::string(32, 'x');
    std::string const constant = "\x01"s;
    CHECK(takeable(std::string("\x01")));
    CHECK(takeable(std::vector<char>{'\x01'}));
    CHECK(takeable(std::pmr::string("\x01")));
    CHECK_FALSE(takeable(named));
    CHECK_FALSE(takeable(std::move(constant)));
    CHECK_FALSE(takeable("\x01"));
    CHECK_FALSE(takeable(std::string_view("\x01")));
    CHECK_FALSE(takeable(std::span<char const>(constant)));
    std::span<char const> const data(named);
    auto const l = cbor::lazy::adopt(std::move(named));
    REQUIRE(l.has_value());
    CHECK_EQ(l->encoded().data(), data.data());
}

// get<float>() reads a value as item::get<double>() reads it, and then gives number_out_of_range where float does
// not hold the value exactly, as get<std::uint8_t>() does for 300. 2^24 + 1 needs 25 bits of significand.
TEST_CASE("lazy::get<float>: a value that float holds exactly, else number_out_of_range")
{
    CHECK_EQ(lazy_of_edn("1.5_3").get<float>(), 1.5f);
    CHECK_EQ(lazy_of_edn("1.5_1").get<float>(), 1.5f);
    CHECK_EQ(lazy_of_edn("-21").get<float>(), -21.0f);
    CHECK_EQ(lazy_of_edn("16777216").get<float>(), 16777216.0f);
    CHECK_EQ(lazy_of_edn("16777217").get<float>(), std::unexpected(error::number_out_of_range));
    CHECK_EQ(lazy_of_edn("0.1_3").get<float>(), std::unexpected(error::number_out_of_range));
    CHECK_EQ(lazy_of_edn("\"a\"").get<float>(), std::unexpected(error::incorrect_type));
}

// get<std::string>() gives a text that owns its bytes, so it stays valid after the lazy and its bytes end.
TEST_CASE("lazy::get<std::string>: a copy of the text")
{
    std::string text;
    {
        cbor::lazy const doc = lazy_of_edn(R"({"name": "ann"})");
        auto const at_name = doc.at("name");
        REQUIRE(at_name.has_value());
        auto const name = at_name->get<std::string>();
        REQUIRE(name.has_value());
        text = *name;
    }
    CHECK_EQ(text, "ann"s);
    CHECK_EQ(lazy_of_edn("1").get<std::string>(), std::unexpected(error::incorrect_type));
    CHECK_EQ(lazy_of_edn("h'61'").get<std::string>(), std::unexpected(error::incorrect_type));
}

template <class Owner>
constexpr bool lazy_views = requires(Owner const &owner) { cbor::lazy::view(owner); };

// A lazy reads the bytes of its owner at each step. A std::shared_ptr<std::string> lets the caller grow the string,
// which can free the bytes that the lazy reads, so cbor::lazy::view takes the owner as std::shared_ptr<T const> and
// refuses the other form. A std::shared_ptr<T> converts to std::shared_ptr<T const>, so the caller states the const
// form and the call compiles.
TEST_CASE("lazy::view: an owner of bytes that are not const does not compile")
{
    CHECK(lazy_views<std::shared_ptr<std::string const>>);
    CHECK(lazy_views<std::shared_ptr<std::vector<char> const>>);
    CHECK_FALSE(lazy_views<std::shared_ptr<std::string>>);
    CHECK_FALSE(lazy_views<std::shared_ptr<std::vector<char>>>);
    auto const encoded = cbor::encode(7);
    REQUIRE(encoded.has_value());
    auto const owner = std::make_shared<std::string>(*encoded);
    auto const doc = cbor::lazy::view(std::shared_ptr<std::string const>(owner));
    REQUIRE(doc.has_value());
    CHECK_EQ(doc->get<int>(), 7);
}

// cbor::lazy is an aggregate, so cbor::lazy{} holds no top-level item, and so does the lazy inside a cache
// entry that was not built. Each member read through the null pointer before this test existed; each one now
// refuses it as a wrong use.
TEST_CASE("lazy: every member refuses a lazy that holds no top-level item")
{
    cbor::lazy const none{};
    CHECK_THROWS_AS((void)none.at("a"sv), std::logic_error);
    CHECK_THROWS_AS((void)none.at(0), std::logic_error);
    CHECK_THROWS_AS((void)none.at(0), std::logic_error);
    CHECK_THROWS_AS((void)none.get<std::uint64_t>(), std::logic_error);
    CHECK_THROWS_AS((void)none.get<cbor::typed_array>(), std::logic_error);
    CHECK_THROWS_AS((void)none.elements(), std::logic_error);
    CHECK_THROWS_AS((void)none.entries(), std::logic_error);
    CHECK_THROWS_AS((void)none.to_item(), std::logic_error);
    CHECK_THROWS_AS((void)test::make_value_from_item(none), std::logic_error);
}

// A tag 29 in the content of a bignum or a typed array is no byte string. So the get that interprets the tag refuses it.
TEST_CASE("lazy: get does not follow a tag 29 in the content of a tag")
{
    auto const root = lazy_of("\x83\xd8\x1c\x41\x05\xc2\xd8\x1d\x00\xd8\x40\xd8\x1d\x00"s);
    auto const at_1 = root.at(1);
    auto const read = at_1->get<std::uint64_t>();
    CHECK_EQ(read.error(), error::inadmissible_type_for_tag_content);
    auto const at_2 = root.at(2);
    auto const read_2 = at_2->get<cbor::typed_array>();
    CHECK_EQ(read_2.error(), error::inadmissible_type_for_tag_content);
}

// The value category of the bytes says what lazy::copy does. A moved std::string becomes the owner and
// is not copied; an lvalue, a const rvalue and a literal are copied once. The top-level item stays valid after the caller
// reuses or destroys its buffer.
TEST_CASE("lazy: copy moves an rvalue string and copies everything else")
{
    auto text_of = [](cbor::lazy const &l) {
        auto const r = l.get<std::string_view>();
        REQUIRE(r.has_value());
        return std::string(**r);
    };
    std::string const text(40, 't');
    std::string const message = "\xa1\x61k\x78\x28tttttttttttttttttttttttttttttttttttttttt"s;
    auto buffer = std::make_unique<std::string>(message);
    std::span<char const> const data(*buffer);
    auto const moved = cbor::lazy::adopt(std::move(*buffer));
    REQUIRE(moved.has_value());
    CHECK_EQ(static_cast<void const *>(moved->encoded().data()), static_cast<void const *>(data.data()));
    buffer->assign(message.size(), '\0');
    buffer.reset();
    auto const k = moved->at("k");
    CHECK_EQ(text_of(*k), text);

    std::string lvalue = message;
    auto const copied = test::make_lazy_from_copy(lvalue);
    REQUIRE(copied.has_value());
    CHECK_NE(static_cast<void const *>(copied->encoded().data()), static_cast<void const *>(lvalue.data()));
    CHECK_EQ(lvalue, message);
    lvalue.assign(message.size(), '\0');
    auto const k_2 = copied->at("k");
    CHECK_EQ(text_of(*k_2), text);

    std::string again = message;
    char const *const again_data = again.data();
    auto const from_moved = cbor::lazy::adopt(std::move(again));
    CHECK_EQ(static_cast<void const *>(from_moved->encoded().data()), static_cast<void const *>(again_data));
    auto const from_lvalue = test::make_lazy_from_copy(message);
    CHECK_NE(static_cast<void const *>(from_lvalue->encoded().data()), static_cast<void const *>(message.data()));

    CHECK_EQ(text_of(*test::make_lazy_from_copy("\x63" "abc")), "abc");
    char const *const pointer = "\x62" "ab";
    CHECK_EQ(text_of(*test::make_lazy_from_copy(pointer)), "ab");
    CHECK_EQ(text_of(*test::make_lazy_from_copy("\x61" "a"sv)), "a");
}

// RFC 8949 5.6 lets a decoder that is not in a deterministic profile keep one entry of a repeated key. Every
// lookup stops at the first key that matches and gives its value with no error, also when the second key
// stands after it. The entries and decode read such a map with no error.
TEST_CASE("lazy: a repeated key gives the first entry with no error")
{
    std::string const twice = "\xa2\x61\x61\x01\x61\x61\x02"s;
    auto const a = lazy_of(twice).at("a");
    CHECK_EQ(*a->get<std::uint64_t>(), 1u);
    auto const a_2 = lazy_of("\xa3\x61\x61\x01\x61\x62\x02\x61\x61\x03"s).at("a");
    CHECK_EQ(*a_2->get<std::uint64_t>(), 1u);
    auto const at_1 = lazy_of("\xa2\x01\x01\x18\x01\x02"s).at(1);
    CHECK_EQ(*at_1->get<std::uint64_t>(), 1u);
    auto const at_minus_1 = lazy_of("\xa2\x20\x01\x38\x00\x02"s).at(-1);
    CHECK_EQ(*at_minus_1->get<std::uint64_t>(), 1u);
    auto const b = lazy_of("\xa3\x61\x61\x01\x61\x61\x02\x61\x62\x03"s).at("b");
    CHECK_EQ(*b->get<std::uint64_t>(), 3u);
    CHECK(lazy_of(twice).entries().has_value());
    cbor::lazy const top = lazy_of(twice);
    CHECK(top.to_item().has_value());
    CHECK(test::make_value_from_item(lazy_of(twice)).has_value());
    CHECK(test::make_value_from_item(lazy_of("\x81\xa2\x01\x00\x18\x01\x00"s)).has_value());
}

// A repeated key at depth 3 and a repeated key of the outer map after a nested map are read with no error.
// A lookup gives the value of the first key.
TEST_CASE("lazy: a repeated key at depth 3 is read with no error")
{
    std::string const inner = "\xa1\x61\x61\xa1\x61\x62\xa3\x61\x63\x01\x61\x64\x02\x61\x64\x03"s;
    std::string const outer = "\xa2\x61\x61\xa1\x61\x62\xa1\x61\x63\x01\x61\x61\x00"s;
    CHECK(test::make_value_from_item(lazy_of(inner)).has_value());
    CHECK(test::make_value_from_item(lazy_of(outer)).has_value());
    auto const a = lazy_of(inner).at("a");
    auto const b = a->at("b");
    auto const d = b->at("d");
    CHECK_EQ(*d->get<std::uint64_t>(), 2u);
    auto const a_2 = lazy_of(outer).at("a");
    CHECK(a_2->at("b").has_value());
    CHECK_EQ((cbor::at_path<"$.a.b.d", int>(inner)), 2);
    CHECK(test::query("$..*", lazy_of(inner)).has_value());
    CHECK(test::read_value_at_path("$.a.b.d", lazy_of(inner)).has_value());
    auto const a_3 = lazy_of(inner).at("a");
    auto const b_2 = a_3->at("b");
    CHECK(b_2->to_item().has_value());
}

// The same map many times in one array is no repeated key: a key is compared only with the keys of its own
// map. Every reader takes the array.
TEST_CASE("lazy: an array of the same map many times is read with no error")
{
    // The head 98 40 is an array of 64 items (RFC 8949 3.1, a one-byte argument).
    constexpr int maps = 64;
    std::string doc = "\x98\x40"s;
    for (int i = 0; i < maps; ++i)
        doc += "\xa2\x61\x61\x01\x61\x62\x02"s;
    cbor::lazy const top = lazy_of(doc);
    CHECK(top.to_item().has_value());
    CHECK(test::make_value_from_item(lazy_of(doc)).has_value());
    CHECK(test::query("$..*", lazy_of(doc)).has_value());
    CHECK(test::query("$[*].a", lazy_of(doc)).has_value());
    CHECK_EQ((cbor::at_path<"$[63].b", int>(doc)), 2);
    auto const at_63 = lazy_of(doc).at(63);
    auto const a = at_63->at("a");
    CHECK_EQ(*a->get<std::uint64_t>(), 1u);
}

// size and empty answer as the size and empty of a container. Each comes in std::expected, because the bytes
// are not checked before the call.
TEST_CASE("lazy: size and empty")
{
    cbor::lazy const map = lazy_of(
        "\xa2\x61" "a\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x61" "b"s);
    CHECK_EQ(map.size().value(), 2u);
    CHECK_FALSE(map.empty().value());

    cbor::lazy const array = lazy_of(
        "\x83\x1b\x00\x00\x00\x00\x00\x00\x00\x01\x1b\x00\x00\x00\x00\x00\x00\x00\x02"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s);
    CHECK_EQ(array.size().value(), 3u);
    CHECK_FALSE(array.empty().value());
    CHECK(lazy_of("\x80"s).empty().value());
    CHECK(lazy_of("\xa0"s).empty().value());
    auto const count_3 = lazy_of("\x1b\x00\x00\x00\x00\x00\x00\x00\x01"s).size();
    CHECK_EQ(count_3.error(), error::not_indexable);
    auto const is_empty_5 = lazy_of("\x61" "a"s).empty();
    CHECK_EQ(is_empty_5.error(), error::not_indexable);
    CHECK_EQ(lazy_of("\xd8\x1c\x82\x01\x02"s).size().value(), 2u);
}

// Fault p30: a truncated array or map gave one value more than size(),
// so ranges::distance and the loop disagreed with size().
TEST_CASE("lazy: a cut-off array or map yields exactly size() values")
{
    CHECK_EQ(lazy_of("\x82\x01"s).elements(), std::unexpected(error::too_little_data));
    auto const one = lazy_of("\xa1\x61\x61\x61"s).entries();
    CHECK_EQ(std::ranges::distance(one->begin(), one->end()), 1);
    auto const e = lazy_of("\x83\x01\x19\x00"s).elements();
    std::uint64_t n = 0, with_value = 0;
    for (auto const x : *e) {
        ++n;
        with_value += x.has_value();
    }
    CHECK_EQ(n, e->size());
    CHECK_EQ(with_value, 2u);
    CHECK_EQ(static_cast<std::uint64_t>(std::ranges::distance(*e)), e->size());
    auto const m = lazy_of("\xa2\x61" "a\x01\x61"s).entries();
    n = 0;
    with_value = 0;
    for (auto const x : *m) {
        ++n;
        with_value += x.has_value();
    }
    CHECK_EQ(n, m->size());
    CHECK_EQ(with_value, 1u);
    CHECK_EQ(static_cast<std::uint64_t>(std::ranges::distance(*m)), m->size());
}

// Fault p09: a head that claims 2^64-1 elements gave ssize -1 and
// distance -1, because size() came from the head with no check.
TEST_CASE("lazy: a head that claims more items than bytes is too little data")
{
    CHECK_EQ(lazy_of("\x9b\xff\xff\xff\xff\xff\xff\xff\xff"s).elements(), std::unexpected(error::too_little_data));
    CHECK_EQ(lazy_of("\xbb\xff\xff\xff\xff\xff\xff\xff\xff"s).entries(), std::unexpected(error::too_little_data));
    auto const a = lazy_of("\xbb\xff\xff\xff\xff\xff\xff\xff\xff\x61" "a\x01"s).at("a");
    CHECK_EQ(a.error(),
             error::too_little_data);
}

// Fault p14: each resolve of tag 24 makes a new top-level item, and the
// iterators compared that pointer, so two walks to one pair differed.
TEST_CASE("lazy: iterators into a map inside tag 24 compare equal at the same pair")
{
    auto const l = lazy_of("\xd8\x18\x47\xa2\x61" "a\x01\x61" "b\x02"s);
    auto const first_walk = l.entries();
    auto const second_walk = l.entries();
    auto const f1 = std::ranges::next(first_walk->begin());
    auto const f2 = std::ranges::next(second_walk->begin());
    CHECK(f1 == f2);
    CHECK(f1 != first_walk->begin());
}

// The count check of elements() and entries() reads the argument of the
// head, and an indefinite length has no count, so it is refused first.
TEST_CASE("lazy: elements and entries refuse indefinite length")
{
    CHECK_EQ(lazy_of("\x9f\x01\xff"s).elements(), std::unexpected(error::indefinite_length));
    CHECK_EQ(lazy_of("\xbf\x61" "a\x01\xff"s).entries(), std::unexpected(error::indefinite_length));
}

// The owner decided on 2026-10-13 that a lazy holds only its bytes and its offset, so several threads read one lazy at
// the same time. Two threads read one root lazy through every reader; a thread sanitizer build reports any state that
// they share. The document holds tags 28 and 29, which a lazy reads as plain tags. A typed array, whose element is a
// lazy of its own kind.
TEST_CASE("lazy: two threads read one root lazy" * doctest::skip(!test::threads_available))
{
    constexpr std::size_t threads = 2;
    std::string const s("\x84\xd8\x1c\x65hello\xd8\x1d\x00\xa1\x61k\xd8\x1d\x00\xd8\x40\x42\x01\x02", 23);
    cbor::lazy const l = *test::make_lazy_from_copy(s);
    std::array<std::array<bool, 6>, threads> right{};
    {
        std::vector<std::thread> workers;
        for (std::size_t t = 0; t < threads; ++t)
            workers.emplace_back([&l, &right, t] {
                auto const first = l.at(std::size_t{0});
                auto const text = first.and_then([](cbor::lazy const &r) { return r.get<std::string_view>(); });
                auto const index = l.at_path<"$[1]", std::uint64_t>();
                auto const third = l.at(std::size_t{2});
                auto const k = third.and_then([](cbor::lazy const &m) { return m.at("k"); });
                auto const named = k.and_then([](cbor::lazy const &m) { return m.to_item(); });
                auto const elements = l.elements();
                auto const count = elements.transform([](cbor::lazy_elements const &e) {
                    return std::ranges::distance(e.begin(), e.end());
                });
                std::optional<std::ptrdiff_t> pairs;
                if (third)
                    if (auto const entries = third->entries())
                        pairs = std::ranges::distance(entries->begin(), entries->end());
                auto const element = l.at_path<"$[3][1]", std::uint64_t>();
                bool const reference = [&] {
                    if (!named)
                        return false;
                    auto const tag = (*named)->get<std::pair<std::uint64_t, cbor::item>>();
                    if (!tag || tag->first != 29)
                        return false;
                    auto const mark = tag->second.get<std::uint64_t>();
                    return mark && *mark == 0;
                }();
                right[t] = {text.has_value() && **text == "hello", index == 0u, reference, count == 4, pairs == 1,
                            element == 2u};
            });
        for (std::thread &w : workers)
            w.join();
    }
    for (auto const &r : right)
        for (std::size_t i = 0; i < r.size(); ++i) {
            CAPTURE(i);
            CHECK(r[i]);
        }
}

// A tag 28 may hold a tag 29, as CBOR::XS, cbor2 and cbor-x accept. A lazy passes both tags and reads the index: in
// [28(1), 28(29(0)), 29(1)] the elements read 1, 0 and 1. Take a chain of such values: 28(1) then 28(29(k - 1)) for each
// k. It reads k - 1 at element k. Reading all of them is linear.
TEST_CASE("lazy: a tag 28 that holds a tag 29 reads the index")
{
    std::string const small("\x83\xd8\x1c\x01\xd8\x1c\xd8\x1d\x00\xd8\x1d\x01", 12);
    auto const l = *test::make_lazy_from_copy(small);
    std::array<std::int64_t, 3> const expected{1, 0, 1};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        auto const element = l.at(i);
        CHECK_EQ(*element.and_then([](cbor::lazy const &e) { return e.get<std::int64_t>(); }), expected[i]);
    }
    CHECK_EQ(test::make_lazy_from_copy(std::string("\xd8\x1c\xd8\x1d\x00", 5))->get<std::int64_t>(), 0);

    constexpr std::size_t n = 20000;
    std::string chain("\x9a", 1);
    for (int b = 3; b >= 0; --b)
        chain += static_cast<char>((n >> (8 * b)) & 0xff);
    chain += "\xd8\x1c\x01";
    for (std::size_t k = 1; k < n; ++k) {
        chain += "\xd8\x1c\xd8\x1d\x1a";
        for (int b = 3; b >= 0; --b)
            chain += static_cast<char>(((k - 1) >> (8 * b)) & 0xff);
    }
    auto const all = test::make_lazy_from_copy(chain)->elements();
    REQUIRE(all.has_value());
    std::size_t right = 0;
    std::int64_t k = 0;
    for (auto const e : *all) {
        std::int64_t read = -1;
        if (e) {
            read = e->get<std::int64_t>().value_or(-1);
        }
        right += read == (k == 0 ? 1 : k - 1);
        ++k;
    }
    CHECK_EQ(right, n);
}

// A step into an element that is not in the input gave a lazy with no error. The error came only from the next read. A
// caller that checked only the step went on with a value that does not exist. The step now reads the head of its target
// and gives too_little_data.
TEST_CASE("lazy: a step to an element past the end of the input fails at once")
{
    auto const found = test::make_lazy_from_copy(std::string("\x82\x01", 2))->at(std::size_t{1});
    CHECK_EQ(found.error(), error::too_little_data);
    auto const k = test::make_lazy_from_copy(std::string("\xa1\x61k", 3))->at("k");
    CHECK_EQ(k.error(), error::too_little_data);
    auto const at_1 = test::make_lazy_from_copy(std::string("\xa1\x01", 2))->at(1);
    CHECK_EQ(at_1.error(), error::too_little_data);
    auto const found_2 = test::make_lazy_from_copy(std::string("\x82\x01\x19\x01", 4))->at(std::size_t{1});
    CHECK_EQ(found_2.error(), error::too_little_data);
}

// size() returned the count of the head, also when the bytes after the head cannot hold that many items. A caller
// reserved memory with size(). It reserved what the input claimed. Now size() checks the count against the bytes that
// are left, as elements() and entries() do.
TEST_CASE("lazy size refuses a count that the bytes cannot hold")
{
    using namespace std::string_literals;
    for (std::string const &bytes : {"\x82\x01"s, "\x98\xff"s, "\x9b\x7f\xff\xff\xff\xff\xff\xff\xff\x01"s, "\xa1\x01"s,
                                    "\xbb\xff\xff\xff\xff\xff\xff\xff\xff"s}) {
        auto const doc = test::make_lazy_from_copy(bytes);
        REQUIRE(doc.has_value());
        auto const count = doc->size();
        CHECK_EQ(count.error(), cbor::error::too_little_data);
    }
    auto const pair = test::make_lazy_from_copy("\x82\x01\x02"s);
    REQUIRE(pair.has_value());
    CHECK_EQ(pair->size().value(), std::size_t{2});
}

// Found by fuzz-path on the input d0. RFC 8949 3.4: a tag is followed by its content, so d0 alone ends before its
// content and is not well-formed. A step of a lazy gave not_indexable, and the typed read gave too_little_data. A step
// now passes a tag that it does not read, as the typed read and lazy::get do (RFC 8949 6.1). So both read the missing
// content and give too_little_data.
TEST_CASE("lazy: a step over a tag with no content gives too_little_data")
{
    std::string const doc = "\xd0"s;
    CHECK_EQ(cbor::at_path<"$[0]", int>(doc), std::unexpected(error::too_little_data));
    auto const at_0 = lazy_of(doc).at(0);
    CHECK_EQ(at_0.error(), error::too_little_data);
    auto const a = lazy_of(doc).at("a");
    CHECK_EQ(a.error(), error::too_little_data);
    auto const at_0_2 = lazy_of(doc).at(0);
    CHECK_EQ(at_0_2.error(), error::too_little_data);
    auto const count = lazy_of(doc).size();
    CHECK_EQ(count.error(), error::too_little_data);
    CHECK_EQ(lazy_of(doc).elements(), std::unexpected(error::too_little_data));
    CHECK_EQ(lazy_of(doc).entries(), std::unexpected(error::too_little_data));
}

// The same rule on a well-formed item: tag 1000 over [1, 2] is passed by a step as by the typed read.
TEST_CASE("lazy: a step passes a tag that it does not read")
{
    std::string const doc = "\xd9\x03\xe8\x82\x01\x02"s;
    CHECK_EQ(cbor::at_path<"$[1]", int>(doc), 2);
    auto const at_1 = lazy_of(doc).at(1);
    CHECK_EQ(*at_1->get<int>(), 2);
    CHECK_EQ(*lazy_of(doc).size(), 2u);
}

namespace two_forms
{

// A text of 100 bytes, longer than any small-string buffer, so a moved std::string keeps its heap bytes.
std::string long_text()
{
    return "\x78\x64"s + std::string(100, 'a');
}

cbor::ref<std::string_view> text_data(cbor::lazy const &l)
{
    return *l.get<std::string_view>();
}

} // namespace two_forms

// Owner decision: bytes enter the library in two forms only. An lvalue std::string goes to copy(std::string_view)
// and is copied; the caller's string stays as it was.
TEST_CASE("lazy::copy: an lvalue std::string is copied")
{
    std::string const bytes = two_forms::long_text();
    auto const l = test::make_lazy_from_copy(bytes);
    REQUIRE(l.has_value());
    auto const text = two_forms::text_data(*l);
    CHECK_NE((*text).data(), std::span(bytes).subspan(2).data());
    CHECK_EQ(bytes, two_forms::long_text());
}

// An rvalue std::string goes to copy(std::string&&) and is moved: the lazy reads the same heap bytes.
TEST_CASE("lazy::copy: an rvalue std::string is moved")
{
    std::string bytes = two_forms::long_text();
    std::span<char const> const data(bytes);
    auto const l = cbor::lazy::adopt(std::move(bytes));
    REQUIRE(l.has_value());
    auto const text = two_forms::text_data(*l);
    CHECK_EQ((*text).data(), data.subspan(2).data());
}

// view copies nothing and keeps the owner alive after the caller drops it.
TEST_CASE("lazy::view: the lazy reads the bytes of the owner and keeps it")
{
    auto owner = std::make_shared<std::string const>(two_forms::long_text());
    std::span<char const> const data(*owner);
    auto const l = cbor::lazy::view(owner);
    REQUIRE(l.has_value());
    auto const text = two_forms::text_data(*l);
    CHECK_EQ((*text).data(), data.subspan(2).data());
    CHECK_GT(owner.use_count(), 1);
    owner.reset();
    auto const again = l->get<std::string_view>();
    CHECK_EQ((**again).size(), 100u);
}

// The typed read of a path has the same two forms for a type that views the bytes.
TEST_CASE("at_path: the copy form and the view form of a text")
{
    auto const owner = std::make_shared<std::string const>("\x81"s + two_forms::long_text());
    auto const viewed = cbor::at_path<"$[0]", std::string_view>(owner);
    REQUIRE(viewed.has_value());
    CHECK_EQ((**viewed).data(), std::span(*owner).subspan(3).data());
    auto const copied = cbor::at_path<"$[0]", std::string_view>(std::string(*owner));
    REQUIRE(copied.has_value());
    CHECK_NE((**copied).data(), std::span(*owner).subspan(3).data());
    CHECK_EQ(**copied, **viewed);
    std::string moved = *owner;
    std::span<char const> const data(moved);
    auto const taken = cbor::at_path<"$[0]", std::string_view>(std::move(moved));
    REQUIRE(taken.has_value());
    CHECK_EQ((**taken).data(), data.subspan(3).data());
}

template <class Encoded>
constexpr bool path_views = requires(Encoded &&encoded) {
    cbor::at_path<"$[0]", std::string_view>(std::forward<Encoded>(encoded));
};

template <class Encoded>
constexpr bool query_views = requires(Encoded &&encoded, cbor::path::query<std::string_view> const &q) {
    cbor::at_path(std::forward<Encoded>(encoded), q);
};

// The form of at_path that gives a view and takes no owner moves the bytes into the owner of the result. A string that
// the caller still names would be copied or left behind, so an lvalue does not compile, and the caller writes
// std::move. The rvalue rows show that the moved form compiles.
TEST_CASE("at_path: the form that moves the bytes does not take an lvalue")
{
    CHECK(path_views<std::string>);
    CHECK(path_views<std::vector<char>>);
    CHECK_FALSE(path_views<std::string &>);
    CHECK_FALSE(path_views<std::string const &>);
    CHECK_FALSE(path_views<std::vector<char> &>);
    CHECK(query_views<std::string>);
    CHECK_FALSE(query_views<std::string &>);
    CHECK_FALSE(query_views<std::string const &>);
}

// RFC 8949 3: each data item has at least its initial byte. A step into an array or a map is too_little_data when its
// count is larger than the bytes left. This holds before any element is read, by owner decision, as size() gives.
TEST_CASE("lazy: a count larger than the bytes left is too_little_data before the elements")
{
    for (std::string const &wire : {"\x8c\xff"s, "\x95\xf8\x04"s, "\x95\xbf"s, "\x88\x00\x7f"s, "\x87\xd8\x1c\x1f"s,
                                   "\x85\xd8\x1c\xd8\x1c"s}) {
        CAPTURE(wire);
        auto const count = lazy_of(wire).size();
        CHECK_EQ(count.error(), error::too_little_data);
        auto const at_0 = lazy_of(wire).at(0);
        CHECK_EQ(at_0.error(), error::too_little_data);
        CHECK_EQ(lazy_of(wire).elements(), std::unexpected(error::too_little_data));
    }
    auto const a = lazy_of("\xa2\xff\x00\x00"s).at("a");
    CHECK_EQ(a.error(), error::too_little_data);
    auto const found = lazy_of("\xa2\xff\x00\x00"s).at(std::int64_t{0});
    CHECK_EQ(found.error(), error::too_little_data);
    CHECK_EQ(lazy_of("\xa2\xff\x00\x00"s).entries(), std::unexpected(error::too_little_data));
}

namespace typed_array_index
{

std::string typed_array_of(std::uint64_t const tag, std::string_view const bytes)
{
    std::string wire = "\xd8"s + static_cast<char>(tag);
    if (bytes.size() < 24)
        wire += static_cast<char>(0x40 + bytes.size());
    else
        wire += "\x58"s + static_cast<char>(bytes.size());
    return wire + std::string(bytes);
}

} // namespace typed_array_index

// Owner decision: an array is an array. RFC 8746 2.1 defines tags 64 to 87, except 76, as typed arrays, so a lazy
// step indexes them as at_path does. Each row holds two elements; the second value is written from the table of
// RFC 8746 2.1 (endianness, sign and width of the tag).
TEST_CASE("lazy: an index reads an element of each typed array")
{
    using typed_array_index::typed_array_of;
    struct integer_row {
        std::uint64_t tag;
        std::string_view bytes;
        std::int64_t second;
    };
    integer_row const integers[] = {
        {64, "\x00\xff"sv, 255},
        {65, "\x00\x00\x01\x02"sv, 258},
        {66, "\x00\x00\x00\x00\x01\x02\x03\x04"sv, 0x01020304},
        {67, "\x00\x00\x00\x00\x00\x00\x00\x00\x01\x02\x03\x04\x05\x06\x07\x08"sv, 0x0102030405060708},
        {68, "\x00\xff"sv, 255},
        {69, "\x00\x00\x02\x01"sv, 258},
        {70, "\x00\x00\x00\x00\x04\x03\x02\x01"sv, 0x01020304},
        {71, "\x00\x00\x00\x00\x00\x00\x00\x00\x08\x07\x06\x05\x04\x03\x02\x01"sv, 0x0102030405060708},
        {72, "\x00\xff"sv, -1},
        {73, "\x00\x00\xff\xfe"sv, -2},
        {74, "\x00\x00\x00\x00\xff\xff\xff\xfd"sv, -3},
        {75, "\x00\x00\x00\x00\x00\x00\x00\x00\xff\xff\xff\xff\xff\xff\xff\xfc"sv, -4},
        {77, "\x00\x00\xfe\xff"sv, -2},
        {78, "\x00\x00\x00\x00\xfd\xff\xff\xff"sv, -3},
        {79, "\x00\x00\x00\x00\x00\x00\x00\x00\xfc\xff\xff\xff\xff\xff\xff\xff"sv, -4},
    };
    for (auto const &[tag, bytes, second] : integers) {
        CAPTURE(tag);
        auto const l = lazy_of(typed_array_of(tag, bytes));
        CHECK_EQ(*l.size(), 2u);
        auto const at_0 = l.at(0);
        CHECK_EQ(*at_0->get<std::int64_t>(), 0);
        auto const at_1 = l.at(1);
        CHECK_EQ(*at_1->get<std::int64_t>(), second);
        auto const at_2 = l.at(2);
        CHECK_EQ(at_2.error(), error::index_out_of_bounds);
        auto const elements = l.elements();
        CHECK_EQ(std::ranges::distance(*elements), 2);
        auto const element_1 = *std::ranges::next(elements->begin());
        CHECK_EQ(*element_1->get<std::int64_t>(), second);
    }
    struct float_row {
        std::uint64_t tag;
        std::string_view bytes;
    };
    float_row const floats[] = {
        {80, "\x00\x00\x3e\x00"sv},
        {81, "\x00\x00\x00\x00\x3f\xc0\x00\x00"sv},
        {82, "\x00\x00\x00\x00\x00\x00\x00\x00\x3f\xf8\x00\x00\x00\x00\x00\x00"sv},
        {84, "\x00\x00\x00\x3e"sv},
        {85, "\x00\x00\x00\x00\x00\x00\xc0\x3f"sv},
        {86, "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xf8\x3f"sv},
    };
    for (auto const &[tag, bytes] : floats) {
        CAPTURE(tag);
        auto const l = lazy_of(typed_array_of(tag, bytes));
        CHECK_EQ(*l.size(), 2u);
        auto const at_1_2 = l.at(1);
        CHECK_EQ(std::bit_cast<std::uint64_t>(*at_1_2->get<double>()), 0x3ff8000000000000u);
        auto const at_1_3 = l.at(1);
        auto const read_5 = at_1_3->get<std::int64_t>();
        CHECK_EQ(read_5.error(), error::incorrect_type);
    }
    // A float of 128 bits has no C++ type that the library reads. The index selects the element, and the read
    // of its value is incorrect_type.
    for (std::uint64_t const tag : {83u, 87u}) {
        CAPTURE(tag);
        auto const l = lazy_of(typed_array_of(tag, std::string(32, '\0')));
        CHECK_EQ(*l.size(), 2u);
        auto const element = l.at(1);
        REQUIRE(element.has_value());
        auto const read_6 = element->get<double>();
        CHECK_EQ(read_6.error(), error::incorrect_type);
        auto const read_7 = element->get<std::int64_t>();
        CHECK_EQ(read_7.error(), error::incorrect_type);
    }
    // An element is a number and no container, and its type and its decoded item are those of the number.
    auto const element = lazy_of(typed_array_of(81, "\x00\x00\x00\x00\x3f\xc0\x00\x00"sv)).at(1);
    REQUIRE(element.has_value());
    CHECK_EQ(*element->type(), cbor::type::single_float);
    auto const at_0_2 = element->at(0);
    CHECK_EQ(at_0_2.error(), error::not_indexable);
    auto const element_tree = element->to_item();
    CHECK_EQ((*element_tree)->type(), cbor::type::single_float);
    auto const negative = lazy_of(typed_array_of(72, "\x00\xff"sv)).at(1);
    REQUIRE(negative.has_value());
    CHECK_EQ(*negative->type(), cbor::type::negative_integer);
    // Tag 76 is reserved in RFC 8746 2.1, so it is no typed array.
    auto const at_0_3 = lazy_of(typed_array_of(76, "\x00\x00"sv)).at(0);
    CHECK_EQ(at_0_3.error(), error::not_indexable);
}

// The raw bytes of an element are the input bytes in place, for each of the 23 typed array tags of RFC 8746 2.1.
// They are the only read of a float of 128 bits where C++ has no std::float128_t.
TEST_CASE("lazy: an element of each typed array gives its raw bytes")
{
    using typed_array_index::typed_array_of;
    for (std::uint64_t tag = test::rfc8746::first_typed_array_tag; tag <= test::rfc8746::last_typed_array_tag; ++tag) {
        if (tag == test::rfc8746::reserved_typed_array_tag)
            continue;
        CAPTURE(tag);
        std::size_t const size = std::size_t{1} << ((tag >> 4 & 1) + (tag & 3));
        std::string bytes(2 * size, '\0');
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<char>(i + 1);
        auto const wire = typed_array_of(tag, bytes);
        auto const l = lazy_of(wire);
        auto const element = l.at(1);
        REQUIRE(element.has_value());
        auto const raw = element->get<std::span<std::byte const>>();
        REQUIRE(raw.has_value());
        std::span<std::byte const> const view = **raw;
        CHECK_EQ(view.size(), size);
        CHECK(std::ranges::equal(view, std::as_bytes(std::span(bytes).subspan(size))));
        auto const &encoded = l.encoded();
        CHECK(std::ranges::distance(std::as_bytes(std::span(encoded)).data(), view.data()) >= 0);
        CHECK(std::ranges::distance(view.data(), std::to_address(std::as_bytes(std::span(encoded)).end())) >= 0);
    }
}

// CBOR has no data item of 128 bits for a float (RFC 8949 3.3), so decode() of such an element is incorrect_type. The
// bit patterns below are IEEE 754 binary128. The layout is the sign bit, 15 bits of exponent with bias 16383 and 112
// bits of fraction. The value 1.0 is 3fff 0..0. The value -2.0 is c000 0..0. Infinity is 7fff 0..0. A quiet NaN is 7fff
// 8000 0..0.
TEST_CASE("lazy: an element of a float128 typed array")
{
    using typed_array_index::typed_array_of;
    std::string const zeros(12, '\0');
    std::string const one = "\x3f\xff\x00\x00"s + zeros;
    std::string const minus_two = "\xc0\x00\x00\x00"s + zeros;
    std::string const infinity = "\x7f\xff\x00\x00"s + zeros;
    std::string const nan = "\x7f\xff\x80\x00"s + zeros;
    std::string const big_endian = one + minus_two + infinity + nan;
    std::string little_endian;
    for (std::string const &v : {one, minus_two, infinity, nan})
        little_endian += std::string(v.rbegin(), v.rend());
    for (auto const &[tag, bytes] : {std::pair{std::uint64_t{83}, big_endian}, std::pair{std::uint64_t{87}, little_endian}}) {
        CAPTURE(tag);
        auto const l = lazy_of(typed_array_of(tag, bytes));
        constexpr std::size_t elements = 4;
        CHECK_EQ(*l.size(), elements);
        for (std::size_t i = 0; i < elements; ++i) {
            auto const element = l.at(i);
            REQUIRE(element.has_value());
            CHECK_EQ(element->to_item(), std::unexpected(error::incorrect_type));
            auto const read = element->get<double>();
            CHECK_EQ(read.error(), error::incorrect_type);
            auto const raw = element->get<std::span<std::byte const>>();
            REQUIRE(raw.has_value());
            CHECK(std::ranges::equal(**raw, std::as_bytes(std::span(bytes).subspan(16 * i, 16))));
        }
#ifdef __STDCPP_FLOAT128_T__
        auto const at_0 = l.at(0);
        CHECK_EQ(*at_0->get<std::float128_t>(), std::float128_t{1});
        auto const at_1 = l.at(1);
        CHECK_EQ(*at_1->get<std::float128_t>(), std::float128_t{-2});
        auto const at_2 = l.at(2);
        CHECK_EQ(*at_2->get<std::float128_t>(), std::numeric_limits<std::float128_t>::infinity());
        auto const at_3 = l.at(3);
        auto const n = *at_3->get<std::float128_t>();
        CHECK(n != n);
#endif
    }
#ifdef __STDCPP_FLOAT128_T__
    // A float128 is read only from an element of tag 83 or 87; every other item has no such value.
    auto const at_0_2 = lazy_of(typed_array_of(82, std::string(8, '\0'))).at(0);
    auto const read_6 = at_0_2->get<std::float128_t>();
    CHECK_EQ(read_6.error(),
             error::incorrect_type);
    auto const read_7 = lazy_of("\xf9\x3c\x00"s).get<std::float128_t>();
    CHECK_EQ(read_7.error(), error::incorrect_type);
#endif
}

// at_path gives a float128 element with the same value as lazy::get, both from the encoded bytes and from a lazy. The
// walk over the encoded bytes reads no element of 128 bits. So this test exists to show that the value still comes back
// and that every other item stays incorrect_type.
TEST_CASE("path: at_path reads an element of a float128 typed array")
{
#ifdef __STDCPP_FLOAT128_T__
    using typed_array_index::typed_array_of;
    std::string const zeros(12, '\0');
    std::string const one = "\x3f\xff\x00\x00"s + zeros;
    std::string const minus_two = "\xc0\x00\x00\x00"s + zeros;
    std::string const little_endian = std::string(one.rbegin(), one.rend()) + std::string(minus_two.rbegin(), minus_two.rend());
    for (auto const &[tag, bytes] : {std::pair{std::uint64_t{83}, one + minus_two}, std::pair{std::uint64_t{87}, little_endian}}) {
        CAPTURE(tag);
        std::string const encoded = typed_array_of(tag, bytes);
        CHECK_EQ(cbor::at_path<"$[0]", std::float128_t>(std::string_view(encoded)), std::float128_t{1});
        CHECK_EQ(cbor::at_path<"$[1]", std::float128_t>(std::string_view(encoded)), std::float128_t{-2});
        CHECK_EQ(lazy_of(encoded).at_path<"$[1]", std::float128_t>(), std::float128_t{-2});
        CHECK_EQ(cbor::at_path<"$[2]", std::float128_t>(std::string_view(encoded)),
                 std::unexpected(error::index_out_of_bounds));
    }
    std::string const float64 = typed_array_of(82, std::string(8, '\0'));
    CHECK_EQ(cbor::at_path<"$[0]", std::float128_t>(std::string_view(float64)), std::unexpected(error::incorrect_type));
    CHECK_EQ(cbor::at_path<"$", std::float128_t>("\xf9\x3c\x00"sv), std::unexpected(error::incorrect_type));
#endif
}

// A typed array whose byte string claims more bytes than the input holds is too_little_data at the step. A length that
// is not a multiple of the element size is refused as RFC 8746 2 requires.
TEST_CASE("lazy: a cut typed array is too_little_data")
{
    auto const cut = lazy_of("\xd8\x41\x44\x00\x01"s);
    auto const at_0 = cut.at(0);
    CHECK_EQ(at_0.error(), error::too_little_data);
    auto const count = cut.size();
    CHECK_EQ(count.error(), error::too_little_data);
    CHECK_EQ(cut.elements(), std::unexpected(error::too_little_data));
    auto const at_0_2 = lazy_of("\xd8\x41\x43\x00\x01\x02"s).at(0);
    CHECK_EQ(at_0_2.error(), error::inadmissible_type_for_tag_content);
}

// A typed array inside tag 24 and a typed array under tag 28 are indexed like a typed array in place. A tag 29 is
// a plain tag over its index, so it has no element.
TEST_CASE("lazy: an index reads a typed array through tag 24 and tag 28")
{
    auto const at_1 = lazy_of("\xd8\x18\x45\xd8\x40\x42\x01\x02"s).at(1);
    CHECK_EQ(*at_1->get<int>(), 2);
    auto const doc = lazy_of("\x82\xd8\x1c\xd8\x40\x42\x01\x02\xd8\x1d\x00"s);
    auto const marked = doc.at(0);
    REQUIRE(marked.has_value());
    auto const at_1_2 = marked->at(1);
    CHECK_EQ(*at_1_2->get<int>(), 2);
    CHECK_EQ(*marked->size(), 2u);
    auto const at_1_3 = doc.at(1);
    auto const at_1_4 = at_1_3->at(1);
    CHECK_EQ(at_1_4.error(), error::not_indexable);
}

// lazy does not reject a map with a repeated key (RFC 8949 5.6 leaves that to the decoder). Every way to read
// a key gives the first pair, so that the result does not depend on the form of the call.
TEST_CASE("lazy: a repeated key gives the first pair")
{
    cbor::lazy const twice = lazy_of("\xa3\x61" "a\x01\x61" "b\x02\x61" "a\x03"s);
    auto const a = twice.at("a");
    CHECK(value_at(*a) == V(1));
    auto const query_a = cbor::path::compile<cbor::lazy>("$.a");
    auto const through_query = twice.at_path(*query_a);
    CHECK(value_at(*through_query) == V(1));
    CHECK_EQ(twice.at_path<"$.a", int>(), 1);
    cbor::lazy const numbers = lazy_of("\xa3\x01\x01\x01\x02\x01\x03"s);
    auto const at_1 = numbers.at(1);
    CHECK(value_at(*at_1) == V(1));
}

// RFC 9535 2.3.5.1: a single result needs a singular query. compile refuses any other query for every result type that
// is not cbor::nodelist. A nodelist takes both.
TEST_CASE("lazy: compile refuses a query that is not singular for a single result")
{
    auto const each = []<class T>() {
        CHECK_EQ(cbor::path::compile<T>("$.a[*]"), std::unexpected(error::not_singular_query));
        CHECK_EQ(cbor::path::compile<T>("$..a"), std::unexpected(error::not_singular_query));
        CHECK(cbor::path::compile<T>("$.a[0]").has_value());
    };
    each.template operator()<int>();
    each.template operator()<std::uint64_t>();
    each.template operator()<double>();
    each.template operator()<bool>();
    each.template operator()<std::nullptr_t>();
    each.template operator()<cbor::simple_value>();
    each.template operator()<std::string_view>();
    each.template operator()<std::span<std::byte const>>();
    each.template operator()<cbor::typed_array>();
    each.template operator()<cbor::lazy>();
    CHECK(cbor::path::compile<cbor::nodelist>("$.a[*]").has_value());
    CHECK(cbor::path::compile<cbor::nodelist>("$.a[0]").has_value());
}

// The first paths a user tries that are not JSONPath give invalid_path, for a single result and for a nodelist.
TEST_CASE("lazy: compile gives invalid_path for a text that is not a query")
{
    for (std::string_view const text : {""sv, "$["sv, "a"sv, "$.a["sv}) {
        CHECK_EQ(cbor::path::compile<cbor::nodelist>(text), std::unexpected(error::invalid_path));
        CHECK_EQ(cbor::path::compile<cbor::lazy>(text), std::unexpected(error::invalid_path));
    }
}

namespace
{
template <class T>
constexpr bool bytes_at_path_compiles = requires(
    std::string_view const encoded, cbor::path::query<T> const &e) { cbor::at_path(encoded, e); };
}

// A lazy or a nodelist over a bare string_view would read the buffer of the caller with no owner. So that form does not
// compile; a scalar is copied out, and a view gets a ref with a copy of the bytes.
TEST_CASE("lazy: at_path over bare bytes compiles for a scalar only")
{
    CHECK(bytes_at_path_compiles<int>);
    CHECK(bytes_at_path_compiles<double>);
    CHECK(bytes_at_path_compiles<bool>);
    CHECK(bytes_at_path_compiles<std::nullptr_t>);
    CHECK(bytes_at_path_compiles<cbor::simple_value>);
    CHECK_FALSE(bytes_at_path_compiles<std::string_view>);
    CHECK_FALSE(bytes_at_path_compiles<std::span<std::byte const>>);
    CHECK_FALSE(bytes_at_path_compiles<cbor::typed_array>);
    CHECK_FALSE(bytes_at_path_compiles<cbor::lazy>);
    CHECK_FALSE(bytes_at_path_compiles<cbor::nodelist>);
}

// A query is parsed once and applied many times: to two documents, twice to one, and in each form of
// at_path. The literal form gives the same nodelist.
TEST_CASE("lazy: one query applies to many documents")
{
    std::string const one =
        "\xa1\x61" "a\x82\x1b\x00\x00\x00\x00\x00\x00\x00\x01"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x02"s;
    std::string const two =
        "\xa1\x61" "a\x83\x1b\x00\x00\x00\x00\x00\x00\x00\x03"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x04\x1b\x00\x00\x00\x00\x00\x00\x00\x05"s;
    auto const compiled_all = cbor::path::compile<cbor::nodelist>("$.a[*]");
    auto const compiled_first = cbor::path::compile<int>("$.a[0]");
    auto const &all = *compiled_all;
    auto const &first = *compiled_first;
    cbor::lazy const l1 = *test::make_lazy_from_copy(one);
    cbor::lazy const l2 = *test::make_lazy_from_copy(two);
    auto const nodes_1 = l1.at_path(all);
    CHECK_EQ(nodes_1->size(), 2u);
    auto const nodes_2 = l2.at_path(all);
    CHECK_EQ(nodes_2->size(), 3u);
    auto const again = l1.at_path(all);
    CHECK(*test::make_values_from_nodelist(nodes_1) == *test::make_values_from_nodelist(again));
    auto const fixed = l1.at_path<"$.a[*]", cbor::nodelist>();
    CHECK(*test::make_values_from_nodelist(nodes_1) == *test::make_values_from_nodelist(fixed));
    CHECK_EQ(l1.at_path(first), 1);
    CHECK_EQ(l2.at_path(first), 3);
    CHECK_EQ(cbor::at_path(one, first), 1);
    CHECK_EQ(cbor::at_path(two, first), 3);
    auto const shared = std::make_shared<std::string const>(two);
    auto const shared_nodes = cbor::at_path(shared, all);
    CHECK_EQ(shared_nodes->size(), 3u);
    auto const moved_nodes = cbor::at_path(std::string(two), all);
    CHECK_EQ(moved_nodes->size(), 3u);
    auto const compiled_node = cbor::path::compile<cbor::lazy>("$.a[2]");
    auto const node = cbor::at_path(shared, *compiled_node);
    CHECK((test::make_value_from_item(node) == V(5)));
    std::string const text = "\xa1\x61s\x61x"s;
    auto const compiled_s = cbor::path::compile<std::string_view>("$.s");
    auto const &s = *compiled_s;
    auto const from_view = cbor::at_path(std::string(text), s);
    CHECK_EQ(**from_view, "x"sv);
    auto const from_string = cbor::at_path(std::string(text), s);
    CHECK_EQ(**from_string, "x"sv);
    auto const from_lazy = test::make_lazy_from_copy(text)->at_path(s);
    CHECK_EQ(**from_lazy, "x"sv);
}

// A copy owns its data: it is applied after the original is gone. The run under the address sanitizer shows that
// no read reaches freed memory.
TEST_CASE("lazy: a copy of a query outlives the original")
{
    std::string const doc = "\xa1\x61k\x81\x1b\x00\x00\x00\x00\x00\x00\x00\x07"s;
    auto const compiled = cbor::path::compile<int>("$['k'][0]");
    std::optional<cbor::path::query<int>> original = *compiled;
    cbor::path::query<int> const copy = *original;
    original.reset();
    CHECK_EQ(cbor::at_path(doc, copy), 7);
}

// A moved-from query holds no parsed path. Each apply sees that state and throws std::logic_error, as for any
// other wrong use; the moved-to query applies as before.
TEST_CASE("lazy: a moved-from query is a wrong use")
{
    std::string const doc = "\xa1\x61" "a\x61x"s;
    cbor::lazy const l = *test::make_lazy_from_copy(doc);
    auto const compiled_number = cbor::path::compile<int>("$.a");
    auto number = *compiled_number;
    auto const moved_number = std::move(number);
    CHECK_THROWS_AS((void)cbor::at_path(doc, number), std::logic_error);
    CHECK_THROWS_AS((void)l.at_path(number), std::logic_error);
    CHECK_EQ(cbor::at_path(doc, moved_number), std::unexpected(error::incorrect_type));
    auto const compiled_text = cbor::path::compile<std::string_view>("$.a");
    auto const compiled_other = cbor::path::compile<std::string_view>("$.b");
    auto text = *compiled_text;
    auto other = *compiled_other;
    other = std::move(text);
    CHECK_THROWS_AS((void)cbor::at_path(std::string(doc), text), std::logic_error);
    auto const read = cbor::at_path(std::string(doc), other);
    CHECK_EQ(**read, "x"sv);
    auto const compiled_nodes = cbor::path::compile<cbor::nodelist>("$.*");
    auto nodes = *compiled_nodes;
    auto const moved_nodes = std::move(nodes);
    CHECK_THROWS_AS((void)l.at_path(nodes), std::logic_error);
    auto const read_nodes = l.at_path(moved_nodes);
    CHECK_EQ(read_nodes->size(), 1u);
}

// The parse of a query recurses into each filter. So a query with one filter in another does not compile on a thread
// with a small stack. This holds when the filters nest more often than that stack holds. One filter does compile.
TEST_CASE("lazy: the compile of a query stops where the stack of the thread ends")
{
    std::string const doc = "\x81\x1b\x00\x00\x00\x00\x00\x00\x00\x01"s;
    cbor::lazy const l = *test::make_lazy_from_copy(doc);
    constexpr std::size_t depth = test::levels_beyond_small_stack;
    std::string const deep = "$" + test::repeat("[?@", depth) + ".a" + std::string(depth, ']');
    CHECK_EQ(test::error_on_small_stack([&deep] { return cbor::path::compile<cbor::nodelist>(deep); }),
             error::nesting_depth_exceeded);
    auto const e = cbor::path::compile<cbor::nodelist>("$[?@.a]");
    auto const nodes = l.at_path(*e);
    CHECK(nodes->empty());
}

// A query has no mutable member, so threads apply one const query at once. The run under the thread
// sanitizer shows that no access races.
TEST_CASE("lazy: threads apply one query at once" * doctest::skip(!test::threads_available))
{
    std::string const doc =
        "\xa1\x61" "a\x83\x1b\x00\x00\x00\x00\x00\x00\x00\x01"
        "\x1b\x00\x00\x00\x00\x00\x00\x00\x02\x1b\x00\x00\x00\x00\x00\x00\x00\x03"s;
    cbor::lazy const l = *test::make_lazy_from_copy(doc);
    auto const compiled = cbor::path::compile<cbor::nodelist>("$.a[?@ > 1]");
    auto const &e = *compiled;
    std::array<std::size_t, 4> found{};
    {
        std::array<std::thread, 4> threads;
        for (std::size_t i = 0; i < threads.size(); ++i)
            threads[i] = std::thread([&l, &e, &found, i] {
                auto const nodes = l.at_path(e);
                found[i] = nodes->size();
            });
        for (std::thread &t : threads)
            t.join();
    }
    for (std::size_t const n : found)
        CHECK_EQ(n, 2u);
}

// A container count above 2^32 - 1 does not fit a 32-bit size_t. The count must be compared with the bytes left
// before it is narrowed, so that every target gives the error of the 64-bit build.
TEST_CASE("lazy: a decode checks a container count that does not fit 32 bits")
{
    std::string const array_count = "\x82\x9b\x00\x00\x00\x01\x00\x00\x00\x00\x01"s;
    std::string const map_count = "\x82\xbb\x00\x00\x00\x00\x80\x00\x00\x00\x01"s;
    CHECK_EQ(test::make_lazy_from_copy(array_count)->to_item(), std::unexpected(error::too_little_data));
    CHECK_EQ(test::make_lazy_from_copy(map_count)->to_item(), std::unexpected(error::too_little_data));
}

// A lazy over empty input holds no data item. Its clone must give the error that cbor::decode gives for the same
// input, and must not stop the process.
TEST_CASE("lazy: the clone of empty input gives the error of decode")
{
    auto const empty = test::make_lazy_from_copy(""s);
    REQUIRE(empty.has_value());
    CHECK_EQ(empty->to_item(), std::unexpected(error::too_little_data));
    auto const tree = cbor::decode(std::string_view{});
    CHECK_EQ(empty->to_item(), std::unexpected(tree.error()));
}

// RFC 8746 2.1 (refs/rfc8746.txt:143): the content of a typed array tag is a byte string. A typed array tag whose
// content is not a typed array is refused the same way by every reader. This holds whether the reader reads the content
// or only the tag.
TEST_CASE("lazy: a typed array tag with content that is no byte string is refused by every reader")
{
    std::string const wire = "\xd8\x51\x88\x51\x51\x51\x51\x51\x51\x40\x40\x51\x6b\x40\x40\xf9\x04\x7c\x60\x00\xd8\x51\x0a\x00\x00\x51\xd8\x51\x88\x51\x51\x41\x51\x23\x51\x40\x51\x51\x40\x40\x00\x00\x0a\x51\x51\x51\x52\x51\x75\x40\x40\xc7\x81\x81\x81\xd8\x1c\xed\xd0\xf3\x0b\xa0"s;
    auto const refused = [](auto const &r) { return !r.has_value() && r.error() == error::inadmissible_type_for_tag_content; };
    CHECK(refused(cbor::decode(wire)));
    auto const l = cbor::lazy::adopt(std::string(wire));
    REQUIRE(l.has_value());
    for (char const *const p : {"$['a']", "$['a'][*].*", "$[*]", "$[0]", "$.*", "$..*"}) {
        CAPTURE(p);
        auto const q = cbor::path::compile<cbor::nodelist>(p);
        REQUIRE(q.has_value());
        CHECK(refused(l->at_path(*q)));
    }
    CHECK(refused(l->at(0)));
    CHECK(refused(l->at("a")));
    CHECK(refused(l->size()));
    CHECK(refused(l->to_item()));
}

// The fault: a read through operator-> of a temporary expected<lazy> gave a reference into bytes that the temporary
// freed. Each read here starts at a temporary and is used after the statement ends, so the address sanitizer sees a
// read of freed bytes.
TEST_CASE("lazy: a read through a temporary lazy keeps the bytes alive")
{
    auto const message = [] { return "\x82\x63" "abc\x81\x63" "xyz"s; };
    auto const adopted = cbor::lazy::adopt(message());
    auto const at_0 = adopted->at(0);
    auto const first = at_0->get<std::string_view>();
    REQUIRE(first.has_value());
    CHECK_EQ(**first, "abc"sv);
    auto const adopted_2 = cbor::lazy::adopt(message());
    auto const inner = adopted_2->at(1);
    REQUIRE(inner.has_value());
    auto const at_0_2 = inner->at(0);
    auto const second = at_0_2->get<std::string_view>();
    REQUIRE(second.has_value());
    CHECK_EQ(**second, "xyz"sv);
    auto const adopted_3 = cbor::lazy::adopt(message());
    auto const elements = adopted_3->elements();
    REQUIRE(elements.has_value());
    std::vector<cbor::type> types;
    for (auto const &e : *elements) {
        auto const kind = e->type();
        types.push_back(*kind);
    }
    CHECK_EQ(types, std::vector{cbor::type::text_string, cbor::type::array});
    auto const adopted_4 = cbor::lazy::adopt(message());
    auto const copy = adopted_4->to_item();
    REQUIRE(copy.has_value());
    auto const copy_elements = (*copy)->elements();
    CHECK_EQ(copy_elements->size(), 2u);
}

// A map or an array whose count claims more items than its bytes can hold gives too_little_data before any item is read.
// So a key that stands before the end of a short map is not found, and the elements end at the first step.
TEST_CASE("lazy: a count longer than the bytes is too_little_data before the first item")
{
    auto const map = cbor::lazy::adopt("\xa2\x61\x6b\x01"s);
    REQUIRE(map);
    auto const k = map->at("k");
    CHECK_EQ(k.error(), error::too_little_data);
    // Three elements over three bytes pass the first check; after the element 100 (two bytes) two elements are
    // left over one byte.
    auto const array = cbor::lazy::adopt("\x83\x18\x64\x01"s);
    REQUIRE(array);
    auto const elements = array->elements();
    REQUIRE(elements);
    auto it = elements->begin();
    auto const element = *it;
    REQUIRE(element);
    CHECK_EQ(element->get<int>().value(), 100);
    ++it;
    REQUIRE(it != elements->end());
    CHECK_EQ((*it), std::unexpected(error::too_little_data));
}

// The type of a count follows its source. The count of an array or a map is the argument of its head, and RFC 8949
// section 3 allows up to 2^64 - 1, so it is a std::uint64_t on every target. The count of a typed array has the same
// type, because one function has one return type. The expectation comes from that decision, not from the header.
TEST_CASE("lazy: each count of a head is a std::uint64_t")
{
    CHECK((std::is_same_v<decltype(std::declval<cbor::lazy const &>().size()), cbor::result<std::uint64_t>>));
    CHECK((std::is_same_v<decltype(std::declval<cbor::lazy const &>().empty()), cbor::result<bool>>));
    CHECK((std::is_same_v<decltype(std::declval<cbor::lazy_elements const &>().size()), std::uint64_t>));
    CHECK((std::is_same_v<decltype(std::declval<cbor::lazy_entries const &>().size()), std::uint64_t>));
}

// A count of 2^32 does not fit a 32-bit std::size_t. With no bytes after the head, size() and elements() compare the
// full count with the bytes that are left, and give too_little_data on every target.
TEST_CASE("lazy: a head that claims 2^32 elements over no bytes is too_little_data")
{
    auto const doc = lazy_of("\x9b\x00\x00\x00\x01\x00\x00\x00\x00"s);
    auto const count = doc.size();
    CHECK_EQ(count.error(), error::too_little_data);
    CHECK_EQ(doc.elements(), std::unexpected(error::too_little_data));
}

// RFC 8746 section 2: the head of a typed array holds the count of its bytes, not of its elements. Tag 70 is uint32 in
// little endian, 4 bytes for each element (RFC 8746 section 2.1, table 1). So 12 bytes are 3 elements, and size() and
// elements().size() give 3, not 12.
TEST_CASE("lazy: the count of a typed array is its whole elements, not its bytes")
{
    auto const doc = lazy_of("\xd8\x46\x4c"s + std::string(12, '\x01'));
    CHECK_EQ(doc.size().value(), 3u);
    auto const elements = doc.elements();
    REQUIRE(elements.has_value());
    CHECK_EQ(elements->size(), 3u);
}

namespace
{

struct bytes_lazy {
    std::uint64_t a;
    std::vector<std::uint64_t> b;
    bool operator==(bytes_lazy const &) const = default;
};

std::vector<std::uint8_t> unsigned_bytes_of_bytes_lazy(std::string const &bytes)
{
    std::vector<std::uint8_t> out(bytes.size());
    std::ranges::transform(std::as_bytes(std::span(bytes)), out.begin(),
                           [](std::byte const b) { return std::to_integer<std::uint8_t>(b); });
    return out;
}

} // namespace

CBOR_DEFINE_TYPE_MEMBERS(bytes_lazy, cbor::untagged, a, b);

// A byte range reads as the std::string of the same bytes. The bytes come from the encoder of the library, and the
// test reads them as std::vector<std::uint8_t> and as std::span<std::byte const>, the forms that other CBOR libraries take.
TEST_CASE("lazy: view and adopt read a range of bytes as the std::string of the same bytes")
{
    auto const encoded = cbor::encode<bytes_lazy>(bytes_lazy{1, {2, 3}});
    REQUIRE(encoded.has_value());
    auto const owner = std::make_shared<std::string const>(*encoded);
    auto const b = std::as_bytes(std::span(*owner));
    auto const from_b = cbor::lazy::view(owner, b);
    REQUIRE(from_b.has_value());
    CHECK_EQ(from_b->size().value(), std::size_t{2});
    auto const from_u = cbor::lazy::adopt(unsigned_bytes_of_bytes_lazy(*encoded));
    REQUIRE(from_u.has_value());
    CHECK_EQ(from_u->size().value(), std::size_t{2});
}

// A std::vector with no element and a std::string_view with no bytes have no buffer. Each form of the input that holds
// no byte reads as the empty std::string reads: the lazy exists, and each read gives too_little_data.
TEST_CASE("lazy: an input with no byte reads the same in every form")
{
    auto const owner = std::make_shared<std::vector<char> const>();
    auto const text = cbor::lazy::adopt(std::string{});
    auto const spanned = cbor::lazy::view(owner, std::span<char const>(*owner));
    auto const shared = cbor::lazy::view(owner);
    auto const adopted = cbor::lazy::adopt(std::vector<char>{});
    REQUIRE(text.has_value());
    auto const error_of = [](auto const &read) {
        REQUIRE_FALSE(read.has_value());
        return read.error();
    };
    auto const one = cbor::path::compile<cbor::lazy>("$[0]");
    auto const many = cbor::path::compile<cbor::nodelist>("$[*]");
    REQUIRE(one.has_value());
    REQUIRE(many.has_value());
    for (auto const *form : {&spanned, &shared, &adopted}) {
        REQUIRE(form->has_value());
        cbor::lazy const &l = **form;
        CHECK(l.encoded().empty());
        CHECK_EQ(error_of(l.type()), error_of(text->type()));
        CHECK_EQ(error_of(l.type()), error::too_little_data);
        CHECK_EQ(error_of(l.size()), error_of(text->size()));
        CHECK_EQ(error_of(l.empty()), error_of(text->empty()));
        CHECK_EQ(error_of(l.get<std::int64_t>()), error_of(text->get<std::int64_t>()));
        CHECK_EQ(error_of(l.get<std::string_view>()), error_of(text->get<std::string_view>()));
        CHECK_EQ(error_of(l.at(0)), error_of(text->at(0)));
        CHECK_EQ(error_of(l.at("a")), error_of(text->at("a")));
        CHECK_EQ(error_of(l.elements()), error_of(text->elements()));
        CHECK_EQ(error_of(l.entries()), error_of(text->entries()));
        CHECK_EQ(error_of(l.to_item()), error_of(text->to_item()));
        CHECK_EQ(error_of(l.at_path(*one)), error_of(text->at_path(*one)));
        CHECK_EQ(error_of(l.at_path(*many)), error_of(text->at_path(*many)));
        CHECK_EQ(error_of(l.at_path<"$[*]", cbor::nodelist>()), error_of(text->at_path<"$[*]", cbor::nodelist>()));
    }
    std::string_view const view{};
    auto const number = cbor::path::compile<std::int64_t>("$[0]");
    REQUIRE(number.has_value());
    CHECK_EQ(error_of(cbor::at_path(view, *number)), error::too_little_data);
    CHECK_EQ(error_of(cbor::at_path<"$[0]", std::int64_t>(view)), error::too_little_data);
}
