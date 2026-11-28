#include <cbor/cbor.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

namespace c_string_input
{

template <class P>
concept decodes = requires { cbor::decode(std::declval<P const &>()); };

template <class P>
concept decodes_cycles = requires { cbor::decode_cycles(std::declval<P const &>()); };

template <class P>
concept sizes = requires { cbor::item_size(std::declval<P const &>()); };

template <class P>
concept writes_notation = requires { cbor::diagnostic_notation(std::declval<P const &>()); };

template <class P>
concept reads_path = requires { cbor::at_path<"$.a", std::int64_t>(std::declval<P const &>()); };

template <class P>
concept reads_query = requires(cbor::path::query<std::int64_t> const &q) { cbor::at_path(std::declval<P const &>(), q); };

}

using namespace c_string_input;

// A char pointer gives no length, and the bytes of CBOR hold NUL, so a read up to the first NUL would read a wrong
// input. Each function that takes the bytes as a std::string_view takes no char pointer, as std::string_view takes no
// std::nullptr_t. The std::string_view rows show that the same call takes the bytes in their own type.
TEST_CASE("c string input: a function that takes encoded bytes does not take a char pointer")
{
    CHECK(decodes<std::string_view>);
    CHECK_FALSE(decodes<char const *>);
    CHECK_FALSE(decodes<char *>);
    CHECK(decodes_cycles<std::string_view>);
    CHECK_FALSE(decodes_cycles<char const *>);
    CHECK_FALSE(decodes_cycles<char *>);
    CHECK(sizes<std::string_view>);
    CHECK_FALSE(sizes<char const *>);
    CHECK_FALSE(sizes<char *>);
    CHECK(writes_notation<std::string_view>);
    CHECK_FALSE(writes_notation<char const *>);
    CHECK_FALSE(writes_notation<char *>);
    CHECK(reads_path<std::string_view>);
    CHECK_FALSE(reads_path<char const *>);
    CHECK_FALSE(reads_path<char *>);
    CHECK(reads_query<std::string_view>);
    CHECK_FALSE(reads_query<char const *>);
    CHECK_FALSE(reads_query<char *>);
}

// A char array of CBOR bytes is a NUL-terminated literal or a buffer whose length the caller knows. A read of all N
// chars takes the NUL of a literal as one more byte, and a read up to the first NUL cuts the bytes where CBOR holds a
// zero. So each function that takes encoded bytes takes no char array, and the caller states the length with
// std::string_view(arr, N) or std::span. The std::span rows show that this form compiles.
TEST_CASE("c string input: a function that takes encoded bytes does not take a char array")
{
    CHECK(decodes<std::span<char const, 4>>);
    CHECK_FALSE(decodes<char[4]>);
    CHECK_FALSE(decodes<char const[4]>);
    CHECK(decodes_cycles<std::span<char const, 4>>);
    CHECK_FALSE(decodes_cycles<char[4]>);
    CHECK_FALSE(decodes_cycles<char const[4]>);
    CHECK(sizes<std::span<char const, 4>>);
    CHECK_FALSE(sizes<char[4]>);
    CHECK_FALSE(sizes<char const[4]>);
    CHECK(writes_notation<std::span<char const, 4>>);
    CHECK_FALSE(writes_notation<char[4]>);
    CHECK_FALSE(writes_notation<char const[4]>);
    CHECK(reads_path<std::span<char const, 4>>);
    CHECK_FALSE(reads_path<char[4]>);
    CHECK_FALSE(reads_path<char const[4]>);
    CHECK(reads_query<std::span<char const, 4>>);
    CHECK_FALSE(reads_query<char[4]>);
    CHECK_FALSE(reads_query<char const[4]>);
}
