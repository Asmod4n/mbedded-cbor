#include <cbor/cbor.hpp>
#include <doctest/doctest.h>

#include "reference.hpp"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <iterator>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace std::string_literals;
using namespace std::string_view_literals;

// Each test in this file is one example of a reference page of the lazy group. The comments of lazy.hpp take the
// examples through the snippet markers. The tests exist so that every example compiles and gives the result that its
// page states.

namespace
{

template <class T>
concept adopt_accepts = requires(T &&t) { cbor::lazy::adopt(std::forward<T>(t)); };

template <class V>
concept front_callable = requires(V const &v) { v.front(); };

}

// The example of the group lazy, in the text of its page. The test exists so that the example compiles and gives the
// values that the page states. The bytes are checked against the encoding of RFC 8949, so that the test does not rely
// on the helpers alone. The snippet makes its bytes, so a reader can copy it. The test checks these bytes against the
// encoder of the tests.
TEST_CASE("doc reference lazy: the example of the group lazy")
{
    std::string const expected = test::encode_in_preferred_form(test::M("name"s, "ann"s, "scores"s, test::A(4, 5, 6)));
    CHECK_EQ(expected, "\xa2\x64\x6e\x61\x6d\x65\x63\x61\x6e\x6e\x66\x73\x63\x6f\x72\x65\x73\x83\x04\x05\x06"s);
    CHECK_EQ(*cbor::diag2cbor(R"({"name": "ann", "scores": [4, 5, 6]})"), expected);
    // [lazy group]
    std::string bytes = *cbor::diag2cbor(R"({"name": "ann", "scores": [4, 5, 6]})");  // 21 bytes
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const name_2 = doc->at("name");
    auto const name = name_2->get<std::string_view>();  // a ref to "ann"
    auto const scores = doc->at("scores");
    auto const count = scores->size();                             // 3
    auto const elements = scores->elements();
    int total = 0;
    for (auto const element : *elements)
        total += element->get<int>().value_or(0);
    // total: 15
    // [lazy group]
    REQUIRE(doc);
    CHECK_EQ(**name, "ann"sv);
    CHECK_EQ(count.value(), 3u);
    CHECK_EQ(total, 15);
}

// lazy.hpp, snippet adopt: the bytes move into the lazy; an lvalue, a view and a literal do not compile.
TEST_CASE("doc reference lazy: adopt")
{
    std::string bytes = test::encode_in_preferred_form(test::M("id"s, 42));
    std::int64_t id = 0;
    // [adopt]
    // bytes: a std::string with {"id": 42}
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    if (doc) {
        auto const at_id = doc->at("id");
        id = at_id->get<std::int64_t>().value_or(0);  // 42
    }
    // [adopt]
    REQUIRE(doc);
    CHECK_EQ(id, 42);
    CHECK(adopt_accepts<std::string>);
    CHECK_FALSE(adopt_accepts<std::string &>);
    CHECK_FALSE(adopt_accepts<std::string const &>);
    CHECK_FALSE(adopt_accepts<std::string_view>);
    CHECK_FALSE(adopt_accepts<char const (&)[3]>);
}

// lazy.hpp, snippet view: both forms read the bytes in place; a null or an empty owner is a wrong use.
TEST_CASE("doc reference lazy: view")
{
    auto const owner = std::make_shared<std::string const>(test::encode_in_preferred_form(test::M("id"s, 42)));
    // [view]
    // owner: a std::shared_ptr<std::string const> with {"id": 42}
    auto const doc = cbor::lazy::view(owner);
    auto const id_2 = doc->at("id");
    auto const id = id_2->get<std::int64_t>();  // 42
    // [view]
    REQUIRE(doc);
    CHECK_EQ(id.value(), 42);
    auto const in_place = cbor::lazy::view(std::shared_ptr<void const>(owner), std::string_view(*owner));
    auto const id_3 = in_place->at("id");
    CHECK_EQ(id_3->get<std::int64_t>().value(), 42);
    CHECK_THROWS_AS((void)cbor::lazy::view(std::shared_ptr<std::string const>()), std::logic_error);
    CHECK_THROWS_AS((void)cbor::lazy::view(std::shared_ptr<void const>(), std::string_view(*owner)),
                    std::logic_error);
}

// lazy.hpp, snippet lazy: a copy is a second position in the same bytes; a lazy with no top-level item is a wrong
// use.
TEST_CASE("doc reference lazy: lazy")
{
    std::string bytes = test::encode_in_preferred_form(test::A(1, 2));
    // [lazy]
    // bytes: a std::string with [1, 2]
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    cbor::lazy const copy = *doc;
    auto const at_1 = copy.at(1);
    auto const second = at_1->get<int>();  // 2
    // cbor::lazy{}.size() throws std::logic_error
    // [lazy]
    CHECK_EQ(second.value(), 2);
    CHECK_THROWS_AS((void)cbor::lazy{}.size(), std::logic_error);
    CHECK_THROWS_AS((void)cbor::lazy{}.at(0), std::logic_error);
    CHECK_THROWS_AS((void)cbor::lazy{}.type(), std::logic_error);
}

// lazy.hpp, snippet at_text_key: a text key, an integer key and a key that is not there; the error of the example.
TEST_CASE("doc reference lazy: at with a text key")
{
    std::string bytes =
        test::encode_in_preferred_form(test::M("cars"s, test::A(test::M("hp"s, 5), test::M("hp"s, 7)), 7, "seven"s));
    // [at_text_key]
    // bytes: a std::string with {"cars": [{"hp": 5}, {"hp": 7}], 7: "seven"}
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const cars = doc->at("cars");
    auto const at_1 = cars->at(1);
    auto const hp_2 = at_1->at("hp");
    auto const hp = hp_2->get<int>(); // 7
    auto const at_7 = doc->at(7);
    auto const seven = at_7->get<std::string_view>();       // a ref to "seven"
    auto const bus = doc->at("bus");                              // key_not_found
    auto const cars_2 = doc->at("cars");
    auto const first = cars_2->at("hp");                 // not_indexable
    // [at_text_key]
    CHECK_EQ(hp.value(), 7);
    CHECK_EQ(**seven, "seven"sv);
    CHECK_EQ(bus.error(), cbor::error::key_not_found);
    CHECK_EQ(first.error(), cbor::error::not_indexable);
}

// lazy.hpp, snippet at: an index; an integer key that the map does not hold gives key_not_found; an index past the end.
TEST_CASE("doc reference lazy: at")
{
    std::string bytes = test::encode_in_preferred_form(test::M("cars"s, test::A(test::M("hp"s, 5), test::M("hp"s, 7))));
    // [at]
    // bytes: a std::string with {"cars": [{"hp": 5}, {"hp": 7}]}
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const cars = doc->at("cars");
    auto const at_1 = cars->at(1);
    auto const hp_2 = at_1->at("hp");
    auto const hp = hp_2->get<int>();  // 7
    auto const first = doc->at(0);                           // key_not_found
    auto const past = cars->at(5);                           // index_out_of_bounds
    // [at]
    CHECK_EQ(hp.value(), 7);
    CHECK_EQ(first.error(), cbor::error::key_not_found);
    CHECK_EQ(past.error(), cbor::error::index_out_of_bounds);
}

// lazy.hpp, snippet at_edn: a byte string key, an array key and a float key behind tag 55799, each as an EDN literal.
TEST_CASE("doc reference lazy: at with an EDN literal")
{
    std::string bytes = cbor::diag2cbor(R"({h'01': "bytes", [1, 2]: "pair", 1.5: "float"})").value();
    // [at_edn]
    // bytes: a std::string with {h'01': "bytes", [1, 2]: "pair", 1.5: "float"}
    using namespace cbor::literals;
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const found = doc->at("h'01'"_edn);
    auto const bytes_value = found->get<std::string_view>();  // a ref to "bytes"
    auto const found_2 = doc->at("[1, 2]"_edn);
    auto const pair_value = found_2->get<std::string_view>();  // a ref to "pair"
    auto const found_3 = doc->at("55799(1.5)"_edn);
    auto const float_value = found_3->get<std::string_view>(); // a ref to "float"
    // [at_edn]
    CHECK_EQ(**bytes_value, "bytes"sv);
    CHECK_EQ(**pair_value, "pair"sv);
    CHECK_EQ(**float_value, "float"sv);
}

// lazy.hpp, snippet at_path: a scalar, a text as a ref, a nodelist, a missing key, the lazy of a node. A query compiled
// at run time.
TEST_CASE("doc reference lazy: at_path")
{
    std::string bytes = test::encode_in_preferred_form(test::M("user"s, test::M("id"s, 42, "tags"s, test::A("a"s, "b"s))));
    // [at_path]
    // bytes: a std::string with {"user": {"id": 42, "tags": ["a", "b"]}}
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const id = doc->at_path<"$.user.id", std::int64_t>();           // 42
    auto const last = doc->at_path<"$.user.tags[-1]", std::string_view>(); // a ref to "b"
    auto const tags = doc->at_path<"$.user.tags[*]", cbor::nodelist>();    // 2 nodes
    // [at_path]
    CHECK_EQ(id.value(), 42);
    CHECK_EQ(**last, "b"sv);
    CHECK_EQ(tags->size(), 2u);
    auto const user_id = doc->at_path<"$.user.id">();
    CHECK_EQ(user_id->get<int>().value(), 42);
    auto const query = cbor::path::compile<std::int64_t>("$.user.id");
    REQUIRE(query);
    CHECK_EQ(doc->at_path(*query), 42);
    CHECK_EQ(doc->at_path<"$.user.age", int>(), std::unexpected(cbor::error::key_not_found));
}

// lazy.hpp, snippet size: the count of the pairs of a map; a value that is not a container has no size.
TEST_CASE("doc reference lazy: size")
{
    std::string bytes = test::encode_in_preferred_form(test::M("a"s, 1, "b"s, 2));
    // [size]
    // bytes: a std::string with {"a": 1, "b": 2}
    auto const map = cbor::lazy::adopt(std::move(bytes));
    auto const pairs = map->size();          // 2
    auto const a = map->at("a");
    auto const none = a->size();  // not_indexable
    // [size]
    CHECK_EQ(pairs.value(), 2u);
    CHECK_EQ(none.error(), cbor::error::not_indexable);
}

// lazy.hpp, snippet empty: an empty and a full array.
TEST_CASE("doc reference lazy: empty")
{
    std::string bytes = test::encode_in_preferred_form(test::M("a"s, test::A(), "b"s, test::A(1)));
    // [empty]
    // bytes: a std::string with {"a": [], "b": [1]}
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const a_2 = doc->at("a");
    auto const a = a_2->empty();  // true
    auto const b_2 = doc->at("b");
    auto const b = b_2->empty();  // false
    // [empty]
    CHECK(a.value());
    CHECK_FALSE(b.value());
}

// lazy.hpp, snippet type: a bignum that fits 64 bits reads as an integer; another tag stays a tag.
TEST_CASE("doc reference lazy: type")
{
    std::string bytes = "\x84\x01\x61\x61\xc2\x41\x05\xc1\x00"s;
    // [type]
    // bytes: a std::string with [1, "a", 2(h'05'), 1(0)]
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const at_0 = doc->at(0);
    auto const one = at_0->type();     // cbor::type::unsigned_integer
    auto const at_1 = doc->at(1);
    auto const text = at_1->type();    // cbor::type::text_string
    auto const at_2 = doc->at(2);
    auto const bignum = at_2->type();  // cbor::type::unsigned_integer
    auto const at_3 = doc->at(3);
    auto const time = at_3->type();    // cbor::type::tag
    // [type]
    CHECK_EQ(one.value(), cbor::type::unsigned_integer);
    CHECK_EQ(text.value(), cbor::type::text_string);
    CHECK_EQ(bignum.value(), cbor::type::unsigned_integer);
    CHECK_EQ(time.value(), cbor::type::tag);
}

// lazy.hpp, snippet get: a text as a ref, an integer, and the two errors of the example.
TEST_CASE("doc reference lazy: get")
{
    std::string bytes = test::encode_in_preferred_form(test::M("name"s, "ann"s, "age"s, 300));
    // [get]
    // bytes: a std::string with {"name": "ann", "age": 300}
    auto const doc = cbor::lazy::adopt(std::move(bytes));
    auto const name_2 = doc->at("name");
    auto const name = name_2->get<std::string_view>();  // a ref to "ann"
    auto const age_2 = doc->at("age");
    auto const age = age_2->get<std::int64_t>();        // 300
    auto const age_3 = doc->at("age");
    auto const small = age_3->get<std::uint8_t>();      // number_out_of_range
    auto const name_3 = doc->at("name");
    auto const other = name_3->get<int>();              // incorrect_type
    // [get]
    CHECK_EQ(**name, "ann"sv);
    CHECK_EQ(age.value(), 300);
    CHECK_EQ(small.error(), cbor::error::number_out_of_range);
    CHECK_EQ(other.error(), cbor::error::incorrect_type);
}

// lazy.hpp, snippet elements: a loop over an array, and an array of indefinite length.
TEST_CASE("doc reference lazy: elements")
{
    std::string bytes = test::encode_in_preferred_form(test::A(1, 2, 3));
    // [elements]
    // bytes: a std::string with [1, 2, 3]
    auto const array = cbor::lazy::adopt(std::move(bytes));
    int sum = 0;
    auto const elements = array->elements();
    for (auto const element : *elements)
        if (element)
            sum += element->get<int>().value_or(0);
    // sum: 6
    // [elements]
    CHECK_EQ(sum, 6);
    auto const adopted = cbor::lazy::adopt("\x9f\x01\xff"s);
    CHECK_EQ(adopted->elements(), std::unexpected(cbor::error::indefinite_length));
    auto const at_0 = array->at(0);
    CHECK_EQ(at_0->elements(), std::unexpected(cbor::error::not_indexable));
}

// lazy.hpp, snippet entries: the pairs of a map in the order of the bytes.
TEST_CASE("doc reference lazy: entries")
{
    std::string bytes = test::encode_in_preferred_form(test::M("a"s, 1, "b"s, 2));
    std::string keys;
    int values = 0;
    // [entries]
    // bytes: a std::string with {"a": 1, "b": 2}
    auto const map = cbor::lazy::adopt(std::move(bytes));
    auto const entries = map->entries();
    for (auto const pair : *entries) {
        if (!pair)
            break;
        auto const key = pair->first.get<std::string_view>();  // "a", then "b"
        keys += **key;
        values = values * 10 + pair->second.get<int>().value_or(0);  // 1, then 2
    }
    // [entries]
    CHECK_EQ(keys, "ab");
    CHECK_EQ(values, 12);
}

// lazy.hpp, snippet clone: the tree of one child; it stays valid after the lazy and its owner end.
TEST_CASE("doc reference lazy: clone")
{
    auto const tree = [] {
        std::string bytes = test::encode_in_preferred_form(test::M("a"s, test::A(1, "x"s)));
        // [to_item]
        // bytes: a std::string with {"a": [1, "x"]}
        auto const doc = cbor::lazy::adopt(std::move(bytes));
        auto const a = doc->at("a");
        auto const copy = a->to_item();  // the tree of [1, "x"], valid after doc ends
        // [to_item]
        return copy;
    }();
    REQUIRE(tree);
    CHECK_EQ((*tree)->type(), cbor::type::array);
    auto const tree_elements = (*tree)->elements();
    auto const children = tree_elements.value();
    REQUIRE_EQ(children.size(), 2u);
    CHECK_EQ(children.next().front().get<std::string_view>().value(), "x"sv);
}

// lazy.hpp, snippet lazy_elements: the range concepts, count_if, a deleted front, and an error that repeats.
TEST_CASE("doc reference lazy: lazy_elements")
{
    CHECK(std::ranges::forward_range<cbor::lazy_elements>);
    CHECK(std::ranges::sized_range<cbor::lazy_elements>);
    CHECK(std::ranges::borrowed_range<cbor::lazy_elements>);
    CHECK_FALSE(front_callable<cbor::lazy_elements>);
    std::string bytes = test::encode_in_preferred_form(test::A(test::M("age"s, 31), test::M("age"s, 20), test::M("age"s, 40)));
    // [lazy_elements]
    // bytes: a std::string with [{"age": 31}, {"age": 20}, {"age": 40}]
    auto const people = cbor::lazy::adopt(std::move(bytes));
    auto const view = people->elements();  // 3 elements
    auto const older = std::ranges::count_if(*view, [](cbor::result<cbor::lazy> const &e) {
        if (!e)
            return false;
        auto const age = e->at("age");
        return age->get<int>().value_or(0) > 30;
    });  // 2
    // [lazy_elements]
    CHECK_EQ(view->size(), 3u);
    CHECK_EQ(older, 2);

    auto const adopted = cbor::lazy::adopt("\x83\x1c\x00\x00"s);
    auto const broken = adopted->elements();
    REQUIRE(broken);
    std::vector<bool> read;
    for (auto const element : *broken)
        read.push_back(element.has_value());
    CHECK_EQ(read, std::vector<bool>{true, false, false});
}

// lazy.hpp, snippet lazy_entries: the range concepts, size, and a standard view over the pairs.
TEST_CASE("doc reference lazy: lazy_entries")
{
    CHECK(std::ranges::forward_range<cbor::lazy_entries>);
    CHECK(std::ranges::sized_range<cbor::lazy_entries>);
    CHECK(std::ranges::borrowed_range<cbor::lazy_entries>);
    CHECK_FALSE(front_callable<cbor::lazy_entries>);
    std::string bytes = test::encode_in_preferred_form(test::M("a"s, 1, "b"s, 2, "c"s, 3));
    // [lazy_entries]
    // bytes: a std::string with {"a": 1, "b": 2, "c": 3}
    auto const map = cbor::lazy::adopt(std::move(bytes));
    auto const view = map->entries();                                  // 3 pairs
    auto const rest = std::ranges::distance(*view | std::views::drop(1));  // 2
    // [lazy_entries]
    CHECK_EQ(view->size(), 3u);
    CHECK_EQ(rest, 2);
}
