#include "reference.hpp"
#include <cbor/describe.hpp>
#include <cbor/diagnostic_notation.hpp>
#include <cbor/encode.hpp>
#include <cbor/schema.hpp>
#include <cbor/structs.hpp>


#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <chrono>
#include <map>
#include <memory>
#include <memory_resource>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

using namespace std::string_literals;
using namespace std::string_view_literals;
using cbor::error;

// Each test in this file is one example of the former advanced structs guide. The tests exist so that every example
// compiles and gives the result that the text states.

namespace doc_advanced_structs
{

struct person {
    std::string name;
    std::uint8_t age;
    bool operator==(person const &) const = default;
};

enum class level : std::uint8_t { low, high };

struct reading {
    std::optional<double> value;
    std::vector<std::uint16_t> samples;
    std::map<std::string, std::int64_t> counts;
    level state;
    std::variant<std::int64_t, std::string> id;
    std::tuple<bool, std::nullptr_t> pair;
    bool operator==(reading const &) const = default;
};

class account
{
    std::string password;

public:
    account() = default;
    account(std::string u, std::uint8_t const l, std::string p)
        : password(std::move(p)), user(std::move(u)), level(l)
    {
    }
    std::string user;
    std::uint8_t level = 0;

    std::string const &password_of() const
    {
        return password;
    }
};

// RFC 8428 6: SenML names the labels n and v with the integers 0 and 2.
struct senml {
    std::string n;
    double v;
};

struct tagged_person {
    std::string name;
    std::int64_t age;
};

} // namespace doc_advanced_structs

namespace doc_advanced_structs
{

template <class Part>
concept decodes_beside = requires(std::shared_ptr<void const> const &o, Part p) {
    cbor::structs<std::string_view>::decode(o, std::forward<Part>(p));
};

} // namespace doc_advanced_structs

CBOR_DEFINE_TYPE(doc_advanced_structs::account, cbor::tag{160061}, CBOR_MEMBER(doc_advanced_structs::account, user),
                 cbor::member{1, &doc_advanced_structs::account::level});

CBOR_DEFINE_TYPE_MEMBERS(doc_advanced_structs::tagged_person, cbor::tag{1800}, name, age);

CBOR_DEFINE_TYPE_MEMBERS(doc_advanced_structs::reading, cbor::untagged, value, samples, counts, state, id, pair);

CBOR_DEFINE_TYPE(doc_advanced_structs::senml, cbor::untagged, cbor::member{0, &doc_advanced_structs::senml::n},
                 cbor::member{2, &doc_advanced_structs::senml::v});

namespace doc_advanced_structs
{

// The section "Encode into a buffer of your own" says that encode with a target appends to the bytes that the
// target holds.
TEST_CASE("doc advanced structs: encode appends to a target")
{
    std::string out;
    CHECK_EQ(cbor::encode<std::uint8_t>(out, 1), 1u);
    CHECK_EQ(cbor::encode<std::uint8_t>(out, 2), 1u);
    CHECK_EQ(out, "\x01\x02"s);
}

// The section "Views into the bytes and their owner" lists the forms of decode. A view in the result points into the
// bytes of the owner.
TEST_CASE("doc advanced structs: the forms of decode")
{
    std::string bytes = encode_in_preferred_form(V("abc"s));
    auto const copied = cbor::structs<std::string_view>::decode(std::string(bytes));
    REQUIRE(copied.has_value());
    CHECK_EQ(**copied, "abc"sv);
    CHECK_NE(static_cast<void const *>((*copied)->data()), static_cast<void const *>(std::span(bytes).subspan(1).data()));

    auto const owner = std::make_shared<std::string const>(bytes);
    auto const held = cbor::structs<std::string_view>::decode(owner);
    REQUIRE(held.has_value());
    CHECK_EQ(static_cast<void const *>((*held)->data()), static_cast<void const *>(std::span(*owner).subspan(1).data()));

    std::string moved = "\x78\x28"s + std::string(40, 'x');
    std::span<char const> const data(moved);
    auto const taken = cbor::structs<std::string_view>::decode(std::move(moved));
    REQUIRE(taken.has_value());
    CHECK_EQ(static_cast<void const *>((*taken)->data()), static_cast<void const *>(data.subspan(2).data()));

    CHECK_THROWS_AS((void)cbor::structs<std::string_view>::decode(std::shared_ptr<std::string const>{}),
                    std::logic_error);

    std::string_view const part(*owner);
    auto const beside = cbor::structs<std::string_view>::decode(owner, part);
    REQUIRE(beside.has_value());
    CHECK_EQ(static_cast<void const *>((*beside)->data()), static_cast<void const *>(std::span(*owner).subspan(1).data()));
    auto const into = cbor::structs<std::string>::decode(owner, part, std::string());
    REQUIRE(into.has_value());
    CHECK_EQ(**into, "abc");
    CHECK_THROWS_AS((void)cbor::structs<std::string_view>::decode(std::shared_ptr<void const>{}, part),
                    std::logic_error);
    CHECK(decodes_beside<std::string_view const &>);
    CHECK_FALSE(decodes_beside<std::string const &>);
}

// The section "Every type" gives the CBOR item of each kind of C++ type.
TEST_CASE("doc advanced structs: the item of each type")
{
    reading const r{2.5, {1, 2}, {{"a", -1}}, level::high, "x"s, {true, nullptr}};
    auto const bytes = cbor::encode<reading>(r);
    REQUIRE(bytes.has_value());
    CHECK_EQ(cbor::diagnostic_notation(*bytes),
             R"({"id": "x", "pair": [true, null], "state": 1, "value": 2.5, "counts": {"a": -1}, "samples": 69(h'01000200')})");
    auto const back = cbor::structs<reading>::decode(std::string(*bytes));
    REQUIRE(back.has_value());
    CHECK(**back == r);

    auto const set = cbor::encode<std::set<std::uint8_t>>({3, 1});
    CHECK_EQ(cbor::diagnostic_notation(*set), "258([1, 3])");
    auto const typed = cbor::encode<std::array<std::byte, 2>>({std::byte{1}, std::byte{2}});
    CHECK_EQ(cbor::diagnostic_notation(*typed), "64(h'0102')");
    auto const time =
        cbor::encode<std::chrono::sys_seconds>(std::chrono::sys_seconds{std::chrono::seconds{1700000000}});
    CHECK_EQ(cbor::diagnostic_notation(*time), "1(1700000000)");
    CHECK_EQ(cbor::structs<float>::decode("\xfb\x3f\xb9\x99\x99\x99\x99\x99\x9a"s), std::unexpected(error::number_out_of_range));
    auto const vector = cbor::structs<std::vector<std::uint16_t>>::decode(encode_in_preferred_form(A(1, 2)));
    REQUIRE(vector.has_value());
    CHECK_EQ(**vector, std::vector<std::uint16_t>{1, 2});
    auto const array = cbor::structs<std::array<double, 2>>::decode(encode_in_preferred_form(A(1.5, 2.5)));
    REQUIRE(array.has_value());
    CHECK_EQ(**array, std::array{1.5, 2.5});
}

// The section "Every type" says that encode throws for a date that does not exist. The value is a wrong use. No CBOR
// item stands for it.
TEST_CASE("doc advanced structs: encode of an invalid date throws")
{
    using namespace std::chrono;
    CHECK_THROWS_AS((void)cbor::encode<year_month_day>(year_month_day{year{2026}, month{2}, day{30}}),
                    std::logic_error);
    auto const date = cbor::encode<year_month_day>(year_month_day{year{1970}, month{1}, day{2}});
    CHECK_EQ(cbor::diagnostic_notation(*date), "100(1)");
}

// The section "Every type" states the width of each NaN that encode writes and that decode keeps its bits. A NaN
// that a float cannot hold exactly is out of range, because a float would lose bits of it.
TEST_CASE("doc advanced structs: a NaN keeps its bits")
{
    auto const bits_of = [](double const d) { return std::bit_cast<std::uint64_t>(d); };
    CHECK_EQ(cbor::encode<double>(std::bit_cast<double>(std::uint64_t{0x7ff8000000000000})), "\xf9\x7e\x00"s);
    CHECK_EQ(cbor::encode<double>(std::bit_cast<double>(std::uint64_t{0x7ff8000020000000})),
             "\xfa\x7f\xc0\x00\x01"s);
    CHECK_EQ(cbor::encode<double>(std::bit_cast<double>(std::uint64_t{0x7ff8000000000001})),
             "\xfb\x7f\xf8\x00\x00\x00\x00\x00\x01"s);
    CHECK_EQ(cbor::encode<float>(std::bit_cast<float>(std::uint32_t{0x7fc00001})), "\xfa\x7f\xc0\x00\x01"s);
    CHECK_EQ(cbor::encode<float>(std::bit_cast<float>(std::uint32_t{0x7fc00000})), "\xf9\x7e\x00"s);
    for (std::uint64_t const nan : {std::uint64_t{0x7ff8000000000000}, std::uint64_t{0x7ff8000020000000},
                                    std::uint64_t{0x7ff8000000000001}}) {
        auto encoded = cbor::encode<double>(std::bit_cast<double>(nan));
        auto const back = cbor::structs<double>::decode(std::move(*encoded));
        REQUIRE(back.has_value());
        CHECK_EQ(bits_of(**back), nan);
    }
    auto const single = cbor::structs<float>::decode("\xfa\x7f\xc0\x00\x01"s);
    REQUIRE(single.has_value());
    CHECK_EQ(std::bit_cast<std::uint32_t>(**single), 0x7fc00001u);
    CHECK_EQ(cbor::structs<float>::decode("\xfb\x7f\xf8\x00\x00\x00\x00\x00\x01"s),
             std::unexpected(error::number_out_of_range));
}

// The section "Structs and keys" shows a description of a class with a private member and an integer key. A description
// with cbor::untagged that gives integer keys and no tag.
TEST_CASE("doc advanced structs: the key of a member")
{
    auto const by_name = cbor::encode<account>(account{"ann", 2, "secret"});
    CHECK_EQ(cbor::diagnostic_notation(*by_name), R"(160061({1: 2, "user": "ann"}))");
    auto const by_number = cbor::encode<senml>(senml{"t", 1.5});
    CHECK_EQ(cbor::diagnostic_notation(*by_number), R"({0: "t", 2: 1.5})");
}

// The section "Structs and keys" says what decode does in four cases. The cases are an unknown key, a repeated key and a
// missing key. The last is a key that is no text and no integer.
TEST_CASE("doc advanced structs: unknown, repeated and missing keys")
{
    auto const extra = cbor::structs<person>::decode(encode_in_preferred_form(M("name"s, "x"s, "age"s, 1, "z"s, 2)));
    REQUIRE(extra.has_value());
    CHECK_EQ((*extra)->name, "x");
    std::string repeated = cbor::diag2cbor(R"({"name": "x", "age": 1, "age": 2})").value();
    CHECK_EQ(cbor::structs<person>::decode(std::move(repeated)), std::unexpected(error::duplicate_key));
    CHECK_EQ(cbor::structs<person>::decode(encode_in_preferred_form(M("name"s, "x"s))), std::unexpected(error::key_not_found));
    for (value const &key : {A(), M(), value{tagged{1000, V(1)}}, A(1, M("a"s, A())), value{tagged{28, V(1)}}}) {
        auto const skipped = cbor::structs<person>::decode(encode_in_preferred_form(M("name"s, "x"s, key, 0, "age"s, 1)));
        REQUIRE(skipped.has_value());
        CHECK_EQ((*skipped)->name, "x");
        CHECK_EQ((*skipped)->age, 1);
    }
}

// The section "Tags" states that a struct carries the tag of its description. That cbor::tagged_item puts a tag on
// content that is not a struct, here COSE_Sign1 of RFC 9052 4.2: tag 18 on an array.
TEST_CASE("doc advanced structs: the tag of a struct")
{
    using cose_sign1 = cbor::tagged_item<18, std::tuple<std::span<std::byte const>, std::map<std::int64_t, std::int64_t>,
                                                        std::span<std::byte const>, std::span<std::byte const>>>;
    auto const sign1 = cbor::structs<cose_sign1>::decode("\xd2\x84\x40\xa0\x40\x40"s);
    REQUIRE(sign1.has_value());
    CHECK_EQ(cbor::encode<cose_sign1>(**sign1), "\xd2\x84\x40\xa0\x40\x40"s);
    auto const bytes = cbor::encode<tagged_person>({"ann", 30});
    REQUIRE(bytes.has_value());
    CHECK_EQ(cbor::diagnostic_notation(*bytes), R"(1800({"age": 30, "name": "ann"}))");
}

// The section "Variants" says that decode takes the first alternative that accepts the item.
TEST_CASE("doc advanced structs: a variant takes the first alternative that accepts the item")
{
    using id = std::variant<std::uint8_t, std::int64_t, std::string>;
    auto const index = [](std::string encoded) {
        auto const r = cbor::structs<id>::decode(std::move(encoded));
        return r ? (**r).index() : std::variant_npos;
    };
    CHECK_EQ(index(encode_in_preferred_form(V(42))), 0u);
    CHECK_EQ(index("\x20"s), 1u);
    CHECK_EQ(index(encode_in_preferred_form(V(256))), 1u);
    CHECK_EQ(index(encode_in_preferred_form(V("x"s))), 2u);
    CHECK_EQ(cbor::structs<id>::decode(encode_in_preferred_form(V(simple{21}))), std::unexpected(error::incorrect_type));
    auto const back = cbor::structs<id>::decode(encode_in_preferred_form(V(42)));
    REQUIRE(back.has_value());
    CHECK_EQ(std::get<std::uint8_t>(**back), 42u);
}

// The section "Tags 28 and 29" says that decode gives invalid_tag for a value under tag 28 or tag 29, and
// skips them in an entry whose key no member has.
TEST_CASE("doc advanced structs: a value under tag 28 or tag 29 is invalid_tag")
{
    auto edn_bytes = cbor::diag2cbor(R"([28("x"), "y"])");
    CHECK_EQ(cbor::structs<std::vector<std::string>>::decode(
                 std::move(edn_bytes.value())),
             std::unexpected(error::invalid_tag));
    auto edn_bytes_2 = cbor::diag2cbor(R"(["x", 29(0)])");
    CHECK_EQ(cbor::structs<std::vector<std::string>>::decode(
                 std::move(edn_bytes_2.value())),
             std::unexpected(error::invalid_tag));
    auto edn_bytes_3 = cbor::diag2cbor(R"({"z": 28(1), "name": "ann", "age": 30})");
    auto const skipped = cbor::structs<person>::decode(
        std::move(edn_bytes_3.value()));
    REQUIRE(skipped.has_value());
    CHECK_EQ((*skipped)->name, "ann");
}

// The section "A memory budget" shows a std::pmr target, and that a refused allocation throws std::bad_alloc.
TEST_CASE("doc advanced structs: a std::pmr target")
{
    using texts = std::pmr::vector<std::pmr::string>;
    auto const encoded = cbor::encode<std::vector<std::string>>({std::string(40, 'a'), std::string(40, 'b')});
    auto const owner = std::make_shared<std::string const>(*encoded);
    std::array<std::byte, 64> small{};
    std::pmr::monotonic_buffer_resource budget(small.data(), small.size(), std::pmr::null_memory_resource());
    CHECK_THROWS_AS(static_cast<void>(cbor::structs<texts>::decode(owner, texts(&budget))), std::bad_alloc);
    std::array<std::byte, 1024> large{};
    std::pmr::monotonic_buffer_resource enough(large.data(), large.size(), std::pmr::null_memory_resource());
    auto const fits = cbor::structs<texts>::decode(owner, texts(&enough));
    REQUIRE(fits.has_value());
    CHECK_EQ((*fits)->size(), 2u);
    CHECK_EQ((*fits)->front().get_allocator().resource(), &enough);
}

// The section "Errors" gives one input for each error that structs gives.
TEST_CASE("doc advanced structs: errors")
{
    CHECK_EQ(cbor::structs<std::uint8_t>::decode(encode_in_preferred_form(V(256))), std::unexpected(error::number_out_of_range));
    CHECK_EQ(cbor::structs<std::string>::decode(encode_in_preferred_form(V(1))), std::unexpected(error::incorrect_type));
    CHECK_EQ((cbor::structs<std::tuple<int, int>>::decode(encode_in_preferred_form(A(1)))), std::unexpected(error::incorrect_type));
    CHECK_EQ(cbor::structs<std::variant<int, std::string>>::decode(encode_in_preferred_form(A())), std::unexpected(error::incorrect_type));
    CHECK_EQ(cbor::structs<std::string>::decode("\x63" "ab"s), std::unexpected(error::too_little_data));
    auto const first = cbor::structs<std::uint8_t>::decode("\x01\x02"s);
    REQUIRE(first.has_value());
    CHECK_EQ(**first, 1u);
}

} // namespace doc_advanced_structs

