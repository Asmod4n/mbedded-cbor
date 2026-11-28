#include <cbor/cbor.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace encode_test
{

std::string bytes_of(std::string_view const edn)
{
    auto const bytes = cbor::diag2cbor(edn);
    REQUIRE(bytes.has_value());
    return *bytes;
}

bool same_bytes(std::span<unsigned char const> const written, std::string_view const expected)
{
    return std::ranges::equal(std::as_bytes(written), std::as_bytes(std::span(expected)));
}

}

using namespace encode_test;

// cbor::encode(value) gives a new std::string, so a user calls cbor::encode(tree) in the same form. The bytes are
// those that cbor::encode(out, item) appends, for a tree of cbor::decode and for one of cbor::decode_cycles.
TEST_CASE("encode: an item and an owning item give a std::string with the bytes of encode(out, item)")
{
    CHECK((std::is_same_v<decltype(cbor::encode(std::declval<cbor::item const>())), cbor::result<std::string>>));
    CHECK((std::is_same_v<decltype(cbor::encode(std::declval<cbor::owning<cbor::item> const &>())),
                          cbor::result<std::string>>));
    for (std::string_view const edn : {R"([1, "a"])", R"({"a": [1, 2.5], "b": h'00ff'})", "1_1"}) {
        CAPTURE(edn);
        std::string const bytes = bytes_of(edn);
        auto const tree = cbor::decode(bytes);
        REQUIRE(tree.has_value());
        std::string appended;
        REQUIRE(cbor::encode(appended, **tree).has_value());
        auto const of_item = cbor::encode(**tree);
        auto const of_owner = cbor::encode(*tree);
        REQUIRE(of_item.has_value());
        REQUIRE(of_owner.has_value());
        CHECK_EQ(*of_item, appended);
        CHECK_EQ(*of_owner, appended);
        CHECK_EQ(*of_item, bytes);
    }
    std::string const cycle = bytes_of("28([29(0)])");
    auto const tree = cbor::decode_cycles(cycle);
    REQUIRE(tree.has_value());
    auto const written = cbor::encode(*tree);
    REQUIRE(written.has_value());
    CHECK_EQ(*written, cycle);
}

// A std::span<unsigned char> is a buffer of bytes as std::span<char> and std::span<std::byte> are. The call writes
// into it what it writes into a std::string, and gives no_buffer_space where the span is too short.
TEST_CASE("encode: a std::span<unsigned char> is a target for an item and for a value")
{
    std::string const bytes = bytes_of(R"([1, "a"])");
    auto const tree = cbor::decode(bytes);
    REQUIRE(tree.has_value());
    std::array<unsigned char, 8> buffer{};
    auto const of_item = cbor::encode(std::span<unsigned char>(buffer), **tree);
    REQUIRE(of_item.has_value());
    CHECK(same_bytes(std::span(buffer).first(*of_item), bytes));

    std::array<unsigned char, 8> value_buffer{};
    auto const of_value = cbor::encode(std::span<unsigned char>(value_buffer), std::string("abc"));
    REQUIRE(of_value.has_value());
    CHECK(same_bytes(std::span(value_buffer).first(*of_value), bytes_of(R"("abc")")));

    std::array<unsigned char, 3> short_buffer{};
    auto const item_too_long = cbor::encode(std::span<unsigned char>(short_buffer), **tree);
    auto const value_too_long = cbor::encode(std::span<unsigned char>(short_buffer), std::string("abc"));
    REQUIRE_FALSE(item_too_long.has_value());
    REQUIRE_FALSE(value_too_long.has_value());
    CHECK_EQ(item_too_long.error(), cbor::error::no_buffer_space);
    CHECK_EQ(value_too_long.error(), cbor::error::no_buffer_space);
}
