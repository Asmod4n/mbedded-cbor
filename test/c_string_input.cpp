#include <cbor/cbor.hpp>

#include <doctest/doctest.h>

#include <cstdint>
#include <string_view>

namespace c_string_input
{

template <class P>
concept decodes = requires(P const p) { cbor::decode(p); };

template <class P>
concept decodes_cycles = requires(P const p) { cbor::decode_cycles(p); };

template <class P>
concept sizes = requires(P const p) { cbor::item_size(p); };

template <class P>
concept writes_notation = requires(P const p) { cbor::diagnostic_notation(p); };

template <class P>
concept reads_path = requires(P const p) { cbor::at_path<"$.a", std::int64_t>(p); };

template <class P>
concept reads_query = requires(P const p, cbor::path::query<std::int64_t> const &q) { cbor::at_path(p, q); };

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
