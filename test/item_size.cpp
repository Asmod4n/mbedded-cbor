#include "reference.hpp"
#include "owned_copy.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace std::string_literals;
using namespace std::string_view_literals;
using cbor::error;

// Ported from test.rb: 'doc_end: basic offset / empty / truncated / with-offset parameter'. The offset
// of mruby-cbor is a substr of the view here. A top-level item that is not complete yet answers
// too_little_data, as RFC 8949 Appendix F allows an application to wait for more bytes.
TEST_CASE("item_size: the end of the first top-level item")
{
    std::string const first = "\x1b\x00\x00\x00\x00\x00\x00\x00\x2a"s;
    std::string const second = "\x65hello"s;
    CHECK_EQ(cbor::item_size(first + second), first.size());
    CHECK_EQ(cbor::item_size(""sv), std::unexpected(error::too_little_data));
    CHECK_EQ(cbor::item_size("\x1b"sv), std::unexpected(error::too_little_data));
    std::string const skip = "\x64skip"s;
    std::string const both = skip + "\x1b\x00\x00\x00\x00\x00\x00\x00\x63"s;
    CHECK_EQ(cbor::item_size(std::string_view(both).substr(skip.size())),
             both.size() - skip.size());
}

// A top-level item of every kind ends where its last byte is, and one byte less is not complete.
TEST_CASE("item_size: every kind, complete and one byte short")
{
    for (std::string_view const doc :
         {"\x00"sv, "\x38\x18"sv, "\x43\x01\x02\x03"sv, "\x62hi"sv, "\x82\x01\x82\x02\x03"sv,
          "\xa1\x61k\x01"sv, "\xc1\x1a\x51\x4b\x67\xb0"sv, "\xf9\x3c\x00"sv, "\xf8\x20"sv}) {
        CHECK_EQ(cbor::item_size(doc), doc.size());
        CHECK_EQ(cbor::item_size(doc.substr(0, doc.size() - 1)), std::unexpected(error::too_little_data));
    }
}

// The same errors as decode, so a stream stops at the same place.
TEST_CASE("item_size: malformed, and deep without an error")
{
    CHECK_EQ(cbor::item_size("\x9f\x01\xff"sv), std::unexpected(error::indefinite_length));
    CHECK_EQ(cbor::item_size("\x1c"sv), std::unexpected(error::syntax_error));
    CHECK_EQ(cbor::item_size("\xf8\x1f"sv), std::unexpected(error::syntax_error));
    CHECK_EQ(cbor::item_size(std::string(17, '\x81') + '\x00'), 18u);
}

// The skip keeps one count of the items still to read and no stack, so item_size reads any nesting depth. Each item
// takes at least one byte, so a count larger than the bytes left is too_little_data at once.
TEST_CASE("item_size: the nesting depth is not bounded, and the count of items is bounded by the bytes")
{
    CHECK_EQ(cbor::item_size(std::string(1025, '\x81') + '\x00'), 1026u);
    CHECK_EQ(cbor::item_size(std::string(100000, '\x81') + '\x00'), 100001u);
    CHECK_EQ(cbor::item_size(std::string(100000, '\xc1') + '\x00'), 100001u);
    CHECK_EQ(cbor::item_size("\x83\x00\x00"sv), std::unexpected(error::too_little_data));
    CHECK_EQ(cbor::item_size("\x9b\xff\xff\xff\xff\xff\xff\xff\xff\x00"sv), std::unexpected(error::too_little_data));
    CHECK_EQ(cbor::item_size("\xbb\x80\x00\x00\x00\x00\x00\x00\x00\x00"sv), std::unexpected(error::too_little_data));
    CHECK_EQ(cbor::item_size("\xbb\x7f\xff\xff\xff\xff\xff\xff\xff\x00"sv), std::unexpected(error::too_little_data));
    CHECK_EQ(cbor::item_size("\x82\x00\x00"sv), 3u);
    CHECK_EQ(cbor::item_size("\xa1\x00\x00"sv), 3u);
}

// RFC 8949 3: each data item has at least its initial byte. By owner decision, item_size refuses a count larger than the
// bytes left. It gives too_little_data before it skips an element.
TEST_CASE("item_size: a count larger than the bytes left is too_little_data before the elements")
{
    for (std::string_view const wire : {"\x8c\xff"sv, "\x95\xf8\x04"sv, "\x95\xbf"sv, "\x88\x00\x7f"sv,
                                        "\x87\xd8\x1c\x1f"sv, "\x85\xd8\x1c\xd8\x1c"sv, "\xa2\xff\x00\x00"sv}) {
        CAPTURE(wire);
        CHECK_EQ(cbor::item_size(wire), std::unexpected(error::too_little_data));
    }
}

// Found by the fuzzer: 28(24(h'83')) holds an embedded array that claims three items and has none. RFC 8949 3.4.5.1 and
// 5.3.2: the outer item is well-formed. The embedded data item is a top-level item of its own, by owner decision.
// item_size frames the outer item. Decode reads the embedded item and gives too_little_data for it.
TEST_CASE("item_size: a cut item inside tag 24 is framed, and decode refuses it")
{
    std::string_view const wire = "\xd8\x1c\xd8\x18\x41\x83"sv;
    CHECK_EQ(cbor::item_size(wire), wire.size());
    auto const top_level = test::make_lazy_from_copy(wire);
    REQUIRE(top_level.has_value());
    CHECK_EQ(top_level->to_item(), std::unexpected(error::too_little_data));
    CHECK_EQ(cbor::item_size("\xd8\x1c\xd8\x18\x41"sv), std::unexpected(error::too_little_data));
}

// item_size takes one pass for each data item. A form that read an item
// again for each item after it would take 10^10 steps for these inputs. The test run would not end in its time.
TEST_CASE("item_size: an array and a map of 100000 data items are read in one pass each")
{
    std::string const array = "\x9a\x00\x01\x86\xa0"s + std::string(100000, '\x00');
    CHECK_EQ(cbor::item_size(array), array.size());
    std::string const map = "\xba\x00\x00\xc3\x50"s + std::string(100000, '\x00');
    CHECK_EQ(cbor::item_size(map), map.size());
}

// item_size counts the bytes of an item in memory. Such a count is a std::size_t, as std::string_view::size gives it.
// The expectation comes from that decision, not from the header.
TEST_CASE("item_size: the size of an item is a std::size_t")
{
    CHECK((std::is_same_v<decltype(cbor::item_size(""sv)), cbor::result<std::size_t>>));
}

namespace
{

constexpr unsigned values_of_additional_information = 32;
constexpr unsigned major_types = 8;

// Gives whether cbor::item_size reads one initial byte as RFC 8949 section 3 says: whole, cut at every length and
// with bytes after it. A constexpr function, so that the same check runs at constant evaluation and at run time.
constexpr bool initial_byte_is_read_as_the_rfc_says(unsigned const initial)
{
    constexpr unsigned greatest_immediate_argument = 23;
    constexpr unsigned first_reserved_information = 28;
    constexpr unsigned indefinite_length = 31;
    constexpr unsigned first_information_with_argument_bytes = 24;
    constexpr unsigned major_byte_string = 2;
    constexpr unsigned major_text_string = 3;
    constexpr unsigned major_array = 4;
    constexpr unsigned major_map = 5;
    constexpr unsigned major_tag = 6;
    constexpr unsigned major_simple = 7;
    constexpr unsigned least_simple_value_with_one_byte = 32;
    constexpr std::size_t bytes_after_the_item = 9;
    unsigned const major = initial / values_of_additional_information;
    unsigned const information = initial % values_of_additional_information;
    std::string item(1, static_cast<char>(initial));
    if (information >= first_reserved_information) {
        error const expected = information == indefinite_length && major >= major_byte_string && major <= major_map
                                   ? error::indefinite_length
                                   : error::syntax_error;
        return cbor::item_size(std::string_view(item)) == std::unexpected(expected) &&
               cbor::item_size(std::string_view(item + std::string(bytes_after_the_item, '\0'))) ==
                   std::unexpected(expected);
    }
    unsigned argument = information;
    if (information > greatest_immediate_argument) {
        argument = least_simple_value_with_one_byte;
        std::size_t argument_size = 1;
        for (unsigned doubling = first_information_with_argument_bytes; doubling < information; ++doubling)
            argument_size += argument_size;
        item += std::string(argument_size - 1, '\0') + static_cast<char>(argument);
    }
    std::size_t const head_size = item.size();
    std::size_t items_inside = 0;
    if (major == major_byte_string || major == major_text_string)
        item += std::string(argument, 'x');
    else if (major == major_array)
        items_inside = argument;
    else if (major == major_map)
        items_inside = std::size_t{argument} + argument;
    else if (major == major_tag)
        items_inside = 1;
    item += std::string(items_inside, '\0');
    bool good = cbor::item_size(std::string_view(item)) == item.size() &&
                cbor::item_size(std::string_view(item + std::string(bytes_after_the_item, '\xff'))) == item.size();
    for (std::size_t length = 0; length < item.size(); ++length)
        good = good && cbor::item_size(std::string_view(item).substr(0, length)) ==
                           std::unexpected(error::too_little_data);
    if (major == major_simple && information == first_information_with_argument_bytes) {
        std::string reserved = item.substr(0, head_size);
        reserved.back() = static_cast<char>(least_simple_value_with_one_byte - 1);
        good = good && cbor::item_size(std::string_view(reserved)) == std::unexpected(error::syntax_error) &&
               cbor::item_size(std::string_view(reserved + std::string(bytes_after_the_item, '\0'))) ==
                   std::unexpected(error::syntax_error);
    }
    return good;
}

template <unsigned Initial>
constexpr bool initial_byte_is_read_at_constant_evaluation = initial_byte_is_read_as_the_rfc_says(Initial);

template <std::size_t... Initial>
constexpr bool each_initial_byte_is_read_at_constant_evaluation(std::index_sequence<Initial...>)
{
    return std::ranges::all_of(
        std::initializer_list<bool>{initial_byte_is_read_at_constant_evaluation<static_cast<unsigned>(Initial)>...},
        std::identity{});
}

// Gives whether an argument of 2^32, 2^63 or 2^64-1 is a value that item_size reads, and as a length or a count
// is too_little_data, and whether the counts of nested arrays are summed.
constexpr bool a_great_argument_is_a_value_and_never_a_step()
{
    constexpr unsigned bits_per_byte = 8;
    constexpr unsigned argument_bytes = 8;
    constexpr unsigned char unsigned_with_eight_bytes = 0x1b;
    constexpr unsigned char byte_string_with_eight_bytes = 0x5b;
    constexpr unsigned char text_string_with_eight_bytes = 0x7b;
    constexpr unsigned char array_with_eight_bytes = 0x9b;
    constexpr unsigned char map_with_eight_bytes = 0xbb;
    constexpr unsigned char array_with_one_byte = 0x98;
    constexpr unsigned nested_arrays = 100;
    constexpr std::size_t size_of_a_head_with_eight_bytes = 9;
    bool good = true;
    for (std::uint64_t const argument :
         {std::uint64_t{1} << 32, std::uint64_t{1} << 63, std::numeric_limits<std::uint64_t>::max()}) {
        std::string wire;
        for (unsigned byte = argument_bytes; byte > 0; --byte)
            wire += static_cast<char>(argument >> (bits_per_byte * (byte - 1)));
        good = good && cbor::item_size(std::string_view(
                           std::string(1, static_cast<char>(unsigned_with_eight_bytes)) + wire)) ==
                           size_of_a_head_with_eight_bytes;
        for (unsigned char const initial :
             {byte_string_with_eight_bytes, text_string_with_eight_bytes, array_with_eight_bytes, map_with_eight_bytes}) {
            std::string const head = std::string(1, static_cast<char>(initial)) + wire;
            good = good && cbor::item_size(std::string_view(head)) == std::unexpected(error::too_little_data) &&
                   cbor::item_size(std::string_view(head + std::string(nested_arrays, '\0'))) ==
                       std::unexpected(error::too_little_data);
        }
    }
    std::string nested;
    for (unsigned count = nested_arrays; count > 0; --count)
        nested += std::string(1, static_cast<char>(array_with_one_byte)) + static_cast<char>(count);
    return good && cbor::item_size(std::string_view(nested)) == std::unexpected(error::too_little_data);
}

// cbor::item_size is a constexpr function. At constant evaluation the compiler refuses a read outside the input
// and every other undefined behaviour, so these lines prove for every initial byte, at every cut length, that the
// read core stays inside its input. Each initial byte is a constant of its own, which keeps each evaluation short.
static_assert(each_initial_byte_is_read_at_constant_evaluation(
    std::make_index_sequence<major_types * values_of_additional_information>{}));
static_assert(a_great_argument_is_a_value_and_never_a_step());

}

// The head reader of the library has a wide read for a head with nine bytes left and an exact read near the
// end of the input. Both read every initial byte as RFC 8949 section 3 says. The expectation is written here
// from the text of the RFC: an additional information up to 23 is the argument, 24 to 27 give an argument of
// 1, 2, 4 or 8 bytes, 28 to 30 are not well-formed, and 31 is an indefinite length for the major types 2 to 5
// and not well-formed for the others. Each input, whole and cut at each length, lies in a buffer of its exact
// size, so the sanitizer sees a read past the input. Bytes after the item take the whole input to the wide read.
TEST_CASE("item_size: every initial byte, whole, cut at every length and with bytes after it")
{
    for (unsigned initial = 0; initial < major_types * values_of_additional_information; ++initial) {
        CAPTURE(initial);
        CHECK(initial_byte_is_read_as_the_rfc_says(initial));
    }
}

// An argument of 2^32, 2^63 or 2^64-1 is a value that item_size reads, and it is a length or a count that no
// input holds. As a length or a count it is too_little_data and never a step past the input, also where a
// std::size_t has 32 bits. The counts of nested arrays are summed: 100 arrays in 200 bytes, with the counts
// 100, 99, 98 and so on, hold fewer items than they claim, and each count alone fits the bytes left.
TEST_CASE("item_size: a great argument as a value, a length and a count, and nested counts")
{
    CHECK(a_great_argument_is_a_value_and_never_a_step());
}
