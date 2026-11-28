#include <cbor/diagnostic_notation.hpp>
#include <cbor/error.hpp>
#include <cbor/lazy.hpp>
#include <cbor/structs.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

using cbor::error;

namespace structs_c_string
{
namespace
{

std::string bytes_of(std::string_view const edn)
{
    auto const bytes = cbor::diag2cbor(edn);
    REQUIRE(bytes.has_value());
    return *bytes;
}

// cbor::encode into a new string and into a span write the same bytes, and cbor::to_edn gives the text that
// cbor::diagnostic_notation gives for them.
template <class T>
void check_written(T const &value, std::string_view const edn)
{
    std::string const expected = bytes_of(edn);
    auto const encoded = cbor::encode<T>(value);
    REQUIRE(encoded.has_value());
    CHECK_EQ(*encoded, expected);
    std::array<char, 64> buffer{};
    auto const written = cbor::encode<T>(std::span<char>(buffer), value);
    REQUIRE(written.has_value());
    CHECK_EQ(std::string_view(std::span(buffer).first(*written)), expected);
    auto const text = cbor::to_edn<T>(value);
    auto const notation = cbor::diagnostic_notation(expected);
    REQUIRE(text.has_value());
    REQUIRE(notation.has_value());
    CHECK_EQ(*text, *notation);
}

// cbor::structs<T>::encode writes the bytes of cbor::encode.
template <class T>
void check_struct_written(T const &value, std::string_view const edn)
{
    check_written(value, edn);
    auto const encoded = cbor::structs<T>::encode(value);
    REQUIRE(encoded.has_value());
    CHECK_EQ(*encoded, bytes_of(edn));
}

struct named {
    char const *name;
};

struct changeable_name {
    char *name;
};

struct code {
    char text[4];
};

template <class T>
concept decodes_from_char_pointer = requires(char const *p) { cbor::structs<T>::decode(p); };

template <class P>
concept adopts = requires(P p) { cbor::lazy::adopt(p); };

template <class P>
concept views = requires(P p) { cbor::lazy::view(p); };

} // namespace
} // namespace structs_c_string

CBOR_DEFINE_TYPE_MEMBERS(structs_c_string::named, cbor::untagged, name);
CBOR_DEFINE_TYPE_MEMBERS(structs_c_string::changeable_name, cbor::untagged, name);
CBOR_DEFINE_TYPE_MEMBERS(structs_c_string::code, cbor::untagged, text);

namespace structs_c_string
{

// std::format and std::ostream write a string literal as its text, without the NUL that ends it.
TEST_CASE("c string: cbor::encode writes a string literal as a text string without its NUL")
{
    check_written("text", R"("text")");
    check_written("", R"("")");
}

// std::basic_string_view of a char array reads the chars up to the first NUL; a full array has no NUL and its text
// is all N chars.
TEST_CASE("c string: a char array writes the chars before its first NUL, or all its chars when none is NUL")
{
    char const with_nul[6] = {'a', 'b', '\0', 'c', 'd', '\0'};
    check_written(with_nul, R"("ab")");
    char const full[3] = {'x', 'y', 'z'};
    check_written(full, R"("xyz")");
}

// std::format reads a char pointer as a C string. The owner decided on 2026-11-27 that an empty pointer is null.
TEST_CASE("c string: a char pointer writes the text before its NUL, and a null pointer writes null")
{
    char const *const text = "ann";
    check_written(text, R"("ann")");
    char const *const empty = nullptr;
    check_written(empty, "null");
    std::string changeable = "bob";
    char *const data = changeable.data();
    check_written(data, R"("bob")");
}

// A member takes the form of the same type outside a struct.
TEST_CASE("c string: a char pointer member and a char array member write text strings")
{
    check_struct_written(named{"ann"}, R"({"name": "ann"})");
    check_struct_written(named{nullptr}, R"({"name": null})");
    std::string changeable = "bob";
    check_struct_written(changeable_name{changeable.data()}, R"({"name": "bob"})");
    check_struct_written(code{"ab"}, R"({"text": "ab"})");
    check_struct_written(code{{'a', 'b', 'c', 'd'}}, R"({"text": "abcd"})");
}

// The text of a char array member reads back; the chars after a short text are NUL, so the array reads as the
// same text again.
TEST_CASE("c string: structs<T>::decode reads a text string into a char array member")
{
    auto const short_text = cbor::structs<code>::decode(bytes_of(R"({"text": "ab"})"));
    REQUIRE(short_text.has_value());
    CHECK(std::ranges::equal((*short_text)->text, std::array{'a', 'b', '\0', '\0'}));
    auto const full = cbor::structs<code>::decode(bytes_of(R"({"text": "abcd"})"));
    REQUIRE(full.has_value());
    CHECK(std::ranges::equal((*full)->text, std::array{'a', 'b', 'c', 'd'}));
    auto const empty = cbor::structs<code>::decode(bytes_of(R"({"text": ""})"));
    REQUIRE(empty.has_value());
    CHECK(std::ranges::equal((*empty)->text, std::array{'\0', '\0', '\0', '\0'}));
}

// A target that held a longer text gets NUL after the new text, so no char of the old text stays.
TEST_CASE("c string: structs<T>::decode into a target fills the chars after the text with NUL")
{
    auto const bytes = std::make_shared<std::string const>(bytes_of(R"({"text": "a"})"));
    auto const r = cbor::structs<code>::decode(bytes, code{{'w', 'x', 'y', 'z'}});
    REQUIRE(r.has_value());
    CHECK(std::ranges::equal((*r)->text, std::array{'a', '\0', '\0', '\0'}));
}

TEST_CASE("c string: structs<T>::decode gives string_length_exceeded for a text longer than the char array")
{
    CHECK_EQ(cbor::structs<code>::decode(bytes_of(R"({"text": "abcde"})")),
             std::unexpected(error::string_length_exceeded));
}

TEST_CASE("c string: structs<T>::decode gives incorrect_type for a char array member that is no text string")
{
    CHECK_EQ(cbor::structs<code>::decode(bytes_of(R"({"text": h'6162'})")),
             std::unexpected(error::incorrect_type));
    CHECK_EQ(cbor::structs<code>::decode(bytes_of(R"({"text": 1})")), std::unexpected(error::incorrect_type));
}

// A char pointer is a text to cbor::encode. As encoded input it would be read up to a NUL that the bytes of CBOR
// can hold, so the forms that take an owner of the bytes do not take it.
TEST_CASE("c string: structs<T>::decode, lazy::adopt and lazy::view do not take a char pointer as encoded input")
{
    CHECK_FALSE(decodes_from_char_pointer<named>);
    CHECK_FALSE(decodes_from_char_pointer<code>);
    CHECK_FALSE(adopts<char const *>);
    CHECK_FALSE(adopts<char *>);
    CHECK_FALSE(views<char const *>);
    CHECK_FALSE(views<char *>);
}

}
