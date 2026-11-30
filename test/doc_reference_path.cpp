#include <cbor/cbor.hpp>
#include <doctest/doctest.h>

#include "reference.hpp"

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

using namespace std::string_literals;
using namespace std::string_view_literals;

// Each test in this file is one example of a reference page of the path group. The comments of query.hpp, path.hpp and
// lazy.hpp take the examples through the snippet markers. The tests exist so that every example compiles and gives the
// result that its page states.

// The snippet of the group path, between the markers "path group". The example on the page of the group path uses four
// things together on a store with books. These are a path at compile time and a nodelist. They are also a descendant
// segment and a filter. The test checks each value that the comments of the example state. The snippet makes its
// bytes, so a reader can copy it. The test checks these bytes against the encoder of the tests.
TEST_CASE("doc reference path: the example of the group path")
{
    std::string const expected = test::encode_in_preferred_form(test::M(
        "store"s, test::M("book"s,
                          test::A(test::M("title"s, "A"s, "price"s, 8), test::M("title"s, "B"s, "price"s, 12),
                                  test::M("title"s, "C"s, "price"s, 9)),
                          "bicycle"s, test::M("price"s, 20))));
    // [path group]
    std::string bytes = *cbor::diag2cbor(R"({"store": {"book": [{"title": "A", "price": 8}, {"title": "B", "price": 12},
                                                              {"title": "C", "price": 9}], "bicycle": {"price": 20}}})");
    auto const bicycle = cbor::at_path<"$.store.bicycle.price", int>(bytes);  // 20
    auto const missing = cbor::at_path<"$.store.bicycle.color", int>(bytes);  // key_not_found
    auto const adopted = cbor::lazy::adopt(std::move(bytes));
    auto const doc = adopted.value();
    auto const prices = doc.at_path<"$.store.book[*].price", cbor::nodelist>();  // 3 nodes: 8, 12, 9
    auto const every = doc.at_path<"$..price", cbor::nodelist>();                // 4 nodes: every price
    auto const cheap = doc.at_path<"$.store.book[?@.price < 10].title", cbor::nodelist>();  // 2 nodes: "A", "C"
    auto const last = (*cheap)[1].get<std::string_view>();                                  // "C"
    auto const none = doc.at_path<"$.store.book[?@.price > 20].title", cbor::nodelist>();   // an empty nodelist
    // [path group]
    CHECK_EQ(doc.encoded(), expected);
    REQUIRE(bicycle);
    CHECK_EQ(*bicycle, 20);
    CHECK_EQ(missing.error(), cbor::error::key_not_found);
    REQUIRE(prices);
    REQUIRE_EQ(prices->size(), 3u);
    CHECK_EQ((*prices)[0].get<int>().value(), 8);
    CHECK_EQ((*prices)[1].get<int>().value(), 12);
    CHECK_EQ((*prices)[2].get<int>().value(), 9);
    REQUIRE(every);
    CHECK_EQ(every->size(), 4u);
    REQUIRE(cheap);
    REQUIRE_EQ(cheap->size(), 2u);
    REQUIRE(last);
    CHECK_EQ(**last, "C"sv);
    auto const first = (*cheap)[0].get<std::string_view>();
    REQUIRE(first);
    CHECK_EQ(**first, "A"sv);
    REQUIRE(none);
    CHECK(none->empty());
}

// query.hpp, snippet at_path: a number reads from a std::string in place, a text needs an owner. A run-time query reads
// the same value as the compile-time path.
TEST_CASE("doc reference path: at_path")
{
    std::string bytes = test::encode_in_preferred_form(test::M("user"s, test::M("id"s, 42, "name"s, "ann"s)));
    std::int64_t run_time = 0;
    // [at_path]
    // bytes: a std::string with {"user": {"id": 42, "name": "ann"}}
    auto const id = cbor::at_path<"$.user.id", std::int64_t>(bytes);          // 42
    auto const owner = std::make_shared<std::string const>(std::move(bytes));
    auto const name = cbor::at_path<"$.user.name", std::string_view>(owner);  // **name: "ann"
    auto const q = cbor::path::compile<std::int64_t>("$.user.id");
    if (q)
        run_time = cbor::at_path(*owner, *q).value_or(0);                    // 42
    // [at_path]
    CHECK_EQ(*id, 42);
    CHECK_EQ(**name, "ann");
    CHECK_EQ(run_time, 42);
    REQUIRE(q.has_value());
    CHECK_EQ(cbor::at_path<"$.user.age", std::int64_t>(*owner), std::unexpected(cbor::error::key_not_found));
}

// query.hpp, the comment of at_path: a moved-from query is a wrong use and throws std::logic_error.
TEST_CASE("doc reference path: at_path with a moved-from query throws")
{
    std::string const bytes = test::encode_in_preferred_form(test::M("id"s, 42));
    auto compiled = cbor::path::compile<std::int64_t>("$.id");
    auto q = compiled.value();
    auto const kept = std::move(q);
    CHECK_THROWS_AS((void)cbor::at_path(bytes, q), std::logic_error);
    CHECK_EQ(cbor::at_path(bytes, kept), 42);
}

// query.hpp, the comment of at_path: T std::string copies the text out of the bytes, so it takes a std::string_view.
TEST_CASE("doc reference path: at_path with a copied value")
{
    std::string const bytes = test::encode_in_preferred_form(test::M("name"s, "ann"s));
    CHECK_EQ(cbor::at_path<"$.name", std::string>(bytes), "ann"s);
}

// query.hpp, snippet compile: compile parses a path at run time; a path with many results needs nodelist.
TEST_CASE("doc reference path: compile")
{
    auto const owner = std::make_shared<std::string const>(test::encode_in_preferred_form(test::M("a"s, test::A(1, 2, 3))));
    std::size_t found = 0;
    // [compile]
    // owner: a std::shared_ptr<std::string const> with {"a": [1, 2, 3]}
    auto const q = cbor::path::compile<cbor::nodelist>("$.a[?@ > 1]");
    if (q)
        if (auto const nodes = cbor::at_path(owner, *q))
            found = nodes->size();                                    // 2
    auto const many = cbor::path::compile<int>("$.a[*]");         // not_singular_query
    auto const broken = cbor::path::compile<cbor::lazy>("$.a[");  // invalid_path
    // [compile]
    REQUIRE(q.has_value());
    CHECK_EQ(found, 2u);
    CHECK_EQ(many.error(), cbor::error::not_singular_query);
    CHECK_EQ(broken.error(), cbor::error::invalid_path);
}

// query.hpp, snippet query: one compiled query reads many items.
TEST_CASE("doc reference path: query")
{
    std::string const first = test::encode_in_preferred_form(test::M("id"s, 1));
    std::string const second = test::encode_in_preferred_form(test::M("id"s, 2, "x"s, 0));
    // [query]
    // first: {"id": 1}, second: {"id": 2, "x": 0}
    auto const q = cbor::path::compile<std::int64_t>("$.id");
    auto const one = cbor::at_path(first, *q);   // 1
    auto const two = cbor::at_path(second, *q);  // 2
    // [query]
    CHECK_EQ(one, 1);
    CHECK_EQ(two, 2);
    CHECK((std::is_same_v<cbor::path::query<std::string_view>::result_type, cbor::ref<std::string_view>>));
    CHECK((std::is_same_v<cbor::path::query<int>::result_type, int>));
}

// lazy.hpp, snippet nodelist: a path with a wildcard gives every match as a lazy in a nodelist. No match is an empty
// nodelist and no error.
TEST_CASE("doc reference path: nodelist")
{
    std::string bytes = test::encode_in_preferred_form(test::M("a"s, test::A(1, 2, 3)));
    // [nodelist]
    // bytes: a std::string with {"a": [1, 2, 3]}
    auto const adopted = cbor::lazy::adopt(std::move(bytes));
    auto const doc = adopted.value();
    auto const nodes = doc.at_path<"$.a[*]", cbor::nodelist>();  // 3 nodes
    auto const third = (*nodes)[2].get<int>();                   // 3
    auto const none = doc.at_path<"$.b", cbor::nodelist>();      // an empty nodelist
    // [nodelist]
    REQUIRE(nodes.has_value());
    CHECK_EQ(nodes->size(), 3u);
    CHECK_EQ(third, 3);
    CHECK(none->empty());
}

namespace
{

// [fixed_string]
template <cbor::fixed_string Path>
std::int64_t read_or_zero(std::string_view const bytes)
{
    return cbor::at_path<Path, std::int64_t>(bytes).value_or(0);
}
// [fixed_string]

} // namespace

// path.hpp, snippet fixed_string: a template of the program passes a path on as a fixed_string.
TEST_CASE("doc reference path: fixed_string")
{
    std::string const bytes = test::encode_in_preferred_form(test::M("id"s, 42));
    // [fixed_string use]
    // bytes: {"id": 42}
    auto const id = read_or_zero<"$.id">(bytes);    // 42
    auto const age = read_or_zero<"$.age">(bytes);  // 0
    // [fixed_string use]
    CHECK_EQ(id, 42);
    CHECK_EQ(age, 0);
}

// path.hpp, snippet is_valid_path_v: the grammar check of a path at compile time.
TEST_CASE("doc reference path: is_valid_path_v")
{
    // [is_valid_path_v]
    bool const descendant = cbor::is_valid_path_v<"$..a">;                // true
    bool const open = cbor::is_valid_path_v<"$.a[">;                      // false
    bool const match = cbor::is_valid_path_v<"$[?match(@.t, 'a.c')]">;    // false
    // [is_valid_path_v]
    CHECK(descendant);
    CHECK_FALSE(open);
    CHECK_FALSE(match);
}

// path.hpp, snippet is_singular_query_v: a singular query has names and indexes only.
TEST_CASE("doc reference path: is_singular_query_v")
{
    // [is_singular_query_v]
    bool const names = cbor::is_singular_query_v<"$.a[0]['b']">;  // true
    bool const wildcard = cbor::is_singular_query_v<"$.a[*]">;    // false
    bool const descendant = cbor::is_singular_query_v<"$..a">;    // false
    bool const open = cbor::is_singular_query_v<"$.a[">;          // false: not valid
    // [is_singular_query_v]
    CHECK(names);
    CHECK_FALSE(wildcard);
    CHECK_FALSE(descendant);
    CHECK_FALSE(open);
}

// path/index.md, CBOR beyond JSON: an integer key, a key in EDN, a path through tag 24 and an element of a typed
// array. The bytes are those of the page.
TEST_CASE("doc reference path: CBOR beyond JSON")
{
    auto const keys = cbor::lazy::adopt("\xa2\x01\x61\x78\x41\x01\x61\x7a"s);
    auto const at_1 = keys->at_path<"$[1]">();
    auto const x = at_1->get<std::string_view>();
    REQUIRE(x);
    CHECK_EQ(**x, "x"sv);
    auto const at_h01 = keys->at_path<"$[h'01']">();
    auto const z = at_h01->get<std::string_view>();
    REQUIRE(z);
    CHECK_EQ(**z, "z"sv);
    auto const embedded = cbor::lazy::adopt("\xa1\x61\x61\xd8\x18\x43\x82\x01\x02"s);
    auto const node = embedded->at_path<"$.a[1]">();
    CHECK_EQ(node->get<int>().value(), 2);
    auto const typed = cbor::lazy::adopt("\xa1\x61\x76\xd8\x45\x44\x07\x00\x08\x00"s);
    auto const element = typed->at_path<"$.v[1]">();
    CHECK_EQ(element->get<int>().value(), 8);
}
