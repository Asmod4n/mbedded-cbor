// The calls of cbor::lazy, of cbor::at_path and of cbor::sequence_reader that the oracle compares, written
// once. lazy_old.cpp includes this file with the library of commit 200bd3b0 behind the name cbor, and
// lazy_oracle.cpp includes it with the library of this tree. So both sides make the same calls, and a
// difference comes from the library. Each function gives one text: the values and the errors in the order of
// the calls. Two equal texts say that every call gave the same value or the same error.
#include <cbor/lazy.hpp>
#include <cbor/query.hpp>
#include <cbor/sequence_reader.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{

// The walk of the oracle recurses with the nesting of the item. It stops at this depth, so that its own stack
// holds a deep item of the corpus.
constexpr std::size_t deepest_walk = 48;

// The walk of one item ends when its text reaches this length. A file of the corpus then costs a bounded
// time.
constexpr std::size_t longest_walk_text = std::size_t{1} << 16;

template <class Result>
void write_error(std::string &out, Result const &read)
{
    out += std::format("E{} ", static_cast<int>(read.error()));
}

template <class T>
void write_scalar(std::string &out, cbor::lazy const &node)
{
    auto const read = node.get<T>();
    if (!read) {
        write_error(out, read);
        return;
    }
    if constexpr (std::same_as<T, std::nullptr_t>)
        out += "null ";
    else if constexpr (std::same_as<T, cbor::simple_value>)
        out += std::format("{} ", static_cast<unsigned>(*read));
    else if constexpr (std::same_as<T, cbor::uint128>)
        out +=
            std::format("{}:{} ", static_cast<std::uint64_t>(*read >> 64), static_cast<std::uint64_t>(*read));
    else if constexpr (std::same_as<T, cbor::int128>)
        out +=
            std::format("{}:{} ", static_cast<std::int64_t>(*read >> 64), static_cast<std::uint64_t>(*read));
    else if constexpr (std::floating_point<T>)
        out += std::format("{:a} ", *read);
    else if constexpr (std::same_as<T, std::int8_t>)
        out += std::format("{} ", int{*read});
    else
        out += std::format("{} ", *read);
}

void write_bytes(std::string &out, std::span<std::byte const> const bytes)
{
    for (std::byte const b : bytes)
        out += std::format("{:02x}", std::to_integer<unsigned>(b));
    out += ' ';
}

// Writes what each public function of a lazy gives at one node, then walks its elements and its pairs.
void write_node(std::string &out, cbor::lazy const &node, std::size_t const depth)
{
    if (out.size() > longest_walk_text)
        return;
    out += std::format("[{} ", node.encoded().size());
    if (auto const type = node.type())
        out += std::format("t{} ", static_cast<int>(*type));
    else
        write_error(out, type);
    write_scalar<std::uint64_t>(out, node);
    write_scalar<std::int64_t>(out, node);
    write_scalar<std::int8_t>(out, node);
    write_scalar<cbor::uint128>(out, node);
    write_scalar<cbor::int128>(out, node);
    write_scalar<double>(out, node);
    write_scalar<float>(out, node);
    write_scalar<bool>(out, node);
    write_scalar<std::nullptr_t>(out, node);
    write_scalar<cbor::simple_value>(out, node);
#ifdef __STDCPP_FLOAT128_T__
    if (auto const wide = node.get<std::float128_t>())
        out += std::format("{:a} ", static_cast<double>(*wide));
    else
        write_error(out, wide);
#endif
    if (auto const text = node.get<std::string_view>())
        write_bytes(out, std::as_bytes(std::span(**text)));
    else
        write_error(out, text);
    if (auto const text = node.get<std::string>())
        write_bytes(out, std::as_bytes(std::span(*text)));
    else
        write_error(out, text);
    if (auto const bytes = node.get<std::span<std::byte const>>())
        write_bytes(out, **bytes);
    else
        write_error(out, bytes);
    if (auto const array = node.get<cbor::typed_array>()) {
        out += std::format("T{} ", (*array)->tag);
        write_bytes(out, (*array)->bytes);
    } else {
        write_error(out, array);
    }
    if (auto const size = node.size())
        out += std::format("n{} ", *size);
    else
        write_error(out, size);
    if (auto const empty = node.empty())
        out += std::format("{} ", *empty);
    else
        write_error(out, empty);
    if (auto const tree = node.to_item())
        out += "tree ";
    else
        out += std::format("X{} ", static_cast<int>(tree.error()));
    for (auto const &child : {node.at(0), node.at(-1), node.at(1), node.at("a"), node.at(std::string_view()),
                              node.at(std::uint64_t{18446744073709551615u}), node.at(cbor::int128{-1} << 64),
                              node.at(cbor::uint128{1} << 64)}) {
        if (child)
            out += std::format("@{} ", child->encoded().size());
        else
            write_error(out, child);
    }
    if (depth == deepest_walk) {
        out += "deep] ";
        return;
    }
    if (auto const elements = node.elements()) {
        out += std::format("e{} ", elements->size());
        for (auto const element : *elements) {
            if (!element) {
                write_error(out, element);
                continue;
            }
            write_node(out, *element, depth + 1);
        }
    } else {
        write_error(out, elements);
    }
    if (auto const entries = node.entries()) {
        out += std::format("m{} ", entries->size());
        for (auto const entry : *entries) {
            if (!entry) {
                write_error(out, entry);
                continue;
            }
            write_node(out, entry->first, depth + 1);
            write_node(out, entry->second, depth + 1);
        }
    } else {
        write_error(out, entries);
    }
    out += "] ";
}

std::string read_lazy(std::string_view const encoded)
{
    try {
        auto const root = cbor::lazy::view(std::make_shared<std::string const>(encoded));
        std::string out;
        if (!root) {
            write_error(out, root);
            return out;
        }
        write_node(out, *root, 0);
        return out;
    } catch (std::exception const &) {
        return "threw";
    }
}

// The fixed set of paths. A path at run time goes through the walker that reads the parsed path, and a path
// at compile time goes through the walker that the compiler generates for it.
constexpr auto paths = std::to_array<std::string_view>({
    "$",
    "$[0]",
    "$[-1]",
    "$[1]",
    "$.a",
    "$['a']",
    "$[0][0]",
    "$.a.b",
    "$[0].a",
    "$.a[0]",
    "$[*]",
    "$.*",
    "$..*",
    "$..a",
    "$..[0]",
    "$[0:2]",
    "$[::-1]",
    "$[1::2]",
    "$[1, 0]",
    "$['a', 0]",
    "$[?@ > 1]",
    "$[?@ == 'a']",
    "$[?@ < 'b']",
    "$[?@.a == 1]",
    "$[?@.a]",
    "$[?!@.a]",
    "$[?length(@) > 1]",
    "$[?count(@.*) > 0]",
    "$[?value(@..a) == 1]",
    "$[?@ == $[0]]",
    "$[?@ != $[0] && @ <= $[1] || @ >= 0]",
    "$[?@ == [1, 2]]",
    "$[?@ == {1: 2}]",
    "$[h'01']",
    "$[1.5]",
    "$[[1, 2]]",
    "$[{1: 2}]",
    "$[true]",
    "$[2(h'01')]",
});

void write_nodes(std::string &out, cbor::result<cbor::nodelist> const &nodes)
{
    if (!nodes) {
        write_error(out, nodes);
        return;
    }
    out += std::format("N{} ", nodes->size());
    for (cbor::lazy const &node : *nodes) {
        out += std::format("@{} ", node.encoded().size());
        if (auto const type = node.type())
            out += std::format("t{} ", static_cast<int>(*type));
        else
            write_error(out, type);
    }
}

template <class Result>
void write_value(std::string &out, Result const &read)
{
    if (!read) {
        write_error(out, read);
        return;
    }
    if constexpr (std::same_as<typename Result::value_type, std::uint8_t>)
        out += std::format("{} ", unsigned{*read});
    else if constexpr (std::floating_point<typename Result::value_type>)
        out += std::format("{:a} ", *read);
    else
        out += std::format("{} ", *read);
}

// The queries of one path, one for each result type. A path that selects many nodes has only the first.
struct queries {
    cbor::result<cbor::path::query<cbor::nodelist>> nodes;
    cbor::result<cbor::path::query<cbor::lazy>> one;
    cbor::result<cbor::path::query<std::int64_t>> integer;
    cbor::result<cbor::path::query<std::uint8_t>> small;
    cbor::result<cbor::path::query<double>> real;
    cbor::result<cbor::path::query<bool>> truth;
    cbor::result<cbor::path::query<std::string_view>> text;
    cbor::result<cbor::path::query<std::span<std::byte const>>> bytes;
    cbor::result<cbor::path::query<cbor::typed_array>> array;
};

std::vector<queries> const &compiled_paths()
{
    static std::vector<queries> const all = [] {
        std::vector<queries> made;
        for (std::string_view const path : paths)
            made.push_back({cbor::path::compile<cbor::nodelist>(path), cbor::path::compile<cbor::lazy>(path),
                            cbor::path::compile<std::int64_t>(path), cbor::path::compile<std::uint8_t>(path),
                            cbor::path::compile<double>(path), cbor::path::compile<bool>(path),
                            cbor::path::compile<std::string_view>(path),
                            cbor::path::compile<std::span<std::byte const>>(path),
                            cbor::path::compile<cbor::typed_array>(path)});
        return made;
    }();
    return all;
}

std::string read_paths(std::string_view const encoded)
{
    try {
        auto const owner = std::make_shared<std::string const>(encoded);
        std::string out;
        for (queries const &q : compiled_paths()) {
            write_nodes(out, cbor::at_path(owner, *q.nodes));
            if (!q.one)
                continue;
            if (auto const node = cbor::at_path(owner, *q.one))
                out += std::format("@{} ", node->encoded().size());
            else
                write_error(out, node);
            write_value(out, cbor::at_path(encoded, *q.integer));
            write_value(out, cbor::at_path(encoded, *q.small));
            write_value(out, cbor::at_path(encoded, *q.real));
            write_value(out, cbor::at_path(encoded, *q.truth));
            if (auto const text = cbor::at_path(owner, *q.text))
                write_bytes(out, std::as_bytes(std::span(**text)));
            else
                write_error(out, text);
            if (auto const bytes = cbor::at_path(owner, *q.bytes))
                write_bytes(out, **bytes);
            else
                write_error(out, bytes);
            if (auto const array = cbor::at_path(owner, *q.array)) {
                out += std::format("T{} ", (*array)->tag);
                write_bytes(out, (*array)->bytes);
            } else {
                write_error(out, array);
            }
        }
        out += "compiled ";
        write_value(out, cbor::at_path<"$.a", std::int64_t>(encoded));
        write_value(out, cbor::at_path<"$[0]", std::int64_t>(encoded));
        write_value(out, cbor::at_path<"$[0][1]", double>(encoded));
        write_value(out, cbor::at_path<"$.a.b", bool>(encoded));
        write_value(out, cbor::at_path<"$[1]", std::string>(encoded));
        if (auto const text = cbor::at_path<"$.a", std::string_view>(owner))
            write_bytes(out, std::as_bytes(std::span(**text)));
        else
            write_error(out, text);
        if (auto const array = cbor::at_path<"$[0]", cbor::typed_array>(owner))
            write_bytes(out, (*array)->bytes);
        else
            write_error(out, array);
        auto const root = cbor::lazy::view(owner);
        if (!root) {
            write_error(out, root);
            return out;
        }
        if (auto const node = root->at_path<"$[0].a">())
            out += std::format("@{} ", node->encoded().size());
        else
            write_error(out, node);
        write_value(out, root->at_path<"$[2]", std::uint64_t>());
        write_nodes(out, root->at_path<"$[*]", cbor::nodelist>());
        write_nodes(out, root->at_path<"$..a", cbor::nodelist>());
        write_nodes(out, root->at_path<"$[0:2]", cbor::nodelist>());
        write_nodes(out, root->at_path<"$[::-1]", cbor::nodelist>());
        write_nodes(out, root->at_path<"$[?@.a > 1]", cbor::nodelist>());
        write_nodes(out, root->at_path<"$[?@ == $[0]]", cbor::nodelist>());
        write_nodes(out, root->at_path<"$[?length(@) > 1 && count(@.*) > 0]", cbor::nodelist>());
        write_nodes(out, root->at_path<"$[?value(@..a) == 1]", cbor::nodelist>());
        write_nodes(out, root->at_path<"$['a', 0, h'01']", cbor::nodelist>());
        return out;
    } catch (std::exception const &) {
        return "threw";
    }
}

// Feeds the bytes in pieces of one size and reads every item that the reader gives.
std::string read_sequence_reader(std::string_view const encoded, std::size_t const piece)
{
    try {
        cbor::sequence_reader reader;
        std::string out;
        for (std::size_t at = 0; at < encoded.size(); at += piece) {
            reader.feed(std::string(encoded.substr(at, piece)));
            for (;;) {
                auto const item = reader.next();
                if (!item) {
                    write_error(out, item);
                    break;
                }
                out += std::format("{} ", item->encoded().size());
                if (auto const type = item->type())
                    out += std::format("t{} ", static_cast<int>(*type));
                else
                    write_error(out, type);
            }
        }
        out += std::format("{} ", reader.empty());
        return out;
    } catch (std::exception const &) {
        return "threw";
    }
}

}
