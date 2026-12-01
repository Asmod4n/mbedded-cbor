// The translation unit whose AST the allow list test reads. It calls each public form of the ported headers,
// so every template of them has an instance that the test can see.
#include <cbor/decode.hpp>
#include <cbor/item.hpp>
#include <cbor/item_size.hpp>
#include <cbor/sequence.hpp>
#include <cbor/structs.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace
{

std::size_t every_public_form_of_an_item(cbor::item const node)
{
    std::size_t sizes = std::to_underlying(node.type()) + node.additional_information() + (node == node ? 1 : 0);
    sizes += static_cast<std::size_t>(node.get<std::uint64_t>().value_or(0));
    sizes += static_cast<std::size_t>(node.get<std::int8_t>().value_or(0));
    sizes += static_cast<std::size_t>(node.get<cbor::uint128>().value_or(0));
    sizes += static_cast<std::size_t>(node.get<cbor::int128>().value_or(0));
    sizes += static_cast<std::size_t>(node.get<double>().value_or(0));
    sizes += node.get<bool>().value_or(false) ? 1 : 0;
    sizes += node.get<std::nullptr_t>() ? 1 : 0;
    sizes += std::to_underlying(node.get<cbor::simple_value>().value_or(cbor::simple_value::null));
    sizes += node.get<std::string_view>().value_or(std::string_view()).size();
    sizes += node.get<std::span<std::byte const>>().value_or(std::span<std::byte const>()).size();
    if (auto const array = node.get<cbor::typed_array>())
        sizes += array->bytes.size() + static_cast<std::size_t>(array->tag);
    if (auto const tagged = node.get<std::pair<std::uint64_t, cbor::item>>())
        sizes += static_cast<std::size_t>(tagged->first) + every_public_form_of_an_item(tagged->second);
    if (auto const elements = node.elements()) {
        sizes += elements->size() + elements->next().size();
        for (cbor::item const element : *elements)
            sizes += every_public_form_of_an_item(element);
    }
    if (auto const pairs = node.pairs()) {
        sizes += pairs->size() + pairs->next().size();
        for (auto const [key, value] : *pairs)
            sizes += every_public_form_of_an_item(key) + every_public_form_of_an_item(value);
    }
    return sizes;
}

}

std::size_t every_public_form_of_the_ported_headers(std::string_view const encoded)
{
    std::size_t sizes = cbor::item_size(encoded).value_or(0);
    sizes += cbor::item_size(std::as_bytes(std::span(encoded))).value_or(0);
    auto const owner = std::make_shared<std::string const>(encoded);
    cbor::sequence const owned(owner);
    cbor::sequence const viewed(owner, std::string_view(*owner));
    for (cbor::sequence const &s : {owned, viewed}) {
        auto item = s.begin();
        cbor::sequence::iterator const at_end;
        while (item != s.end() && !s.empty()) {
            sizes += (*item).value_or(at_end.encoded()).size() + item.encoded().size();
            ++item;
            item++;
        }
    }
    for (auto const &tree : {cbor::decode(encoded), cbor::decode(std::as_bytes(std::span(encoded))),
                             cbor::decode_cycles(encoded), cbor::decode_cycles(std::as_bytes(std::span(encoded)))}) {
        if (!tree)
            continue;
        sizes += every_public_form_of_an_item(**tree);
        if (auto const inner = cbor::encoded_cbor_data_item(*tree, **tree))
            sizes += every_public_form_of_an_item(*inner);
    }
    return sizes;
}

// The types that cbor::structs reads in this unit. Together they reach each function of its read path: a struct
// with keys of text, the numbers, a variant with a bignum, the strings and their views, the containers, a typed
// array, the pointers, a type that holds itself and the clocks.
namespace unit
{

struct inner {
    std::int32_t id;
    std::string name;
};

struct tree {
    std::int32_t v;
    std::vector<tree> kids;
};

struct ring {
    std::int32_t v;
    ring *next;
};

struct every_form {
    bool flag;
    std::uint8_t small;
    std::int64_t number;
    cbor::int128 wide;
    float narrow;
    double precise;
    cbor::simple_value simple;
    std::nullptr_t nothing;
    std::string text;
    std::string_view view;
    std::span<std::byte const> bytes;
    char code[8];
    std::optional<std::string> maybe;
    std::vector<inner> people;
    std::vector<std::uint8_t> blob;
    std::vector<float> floats;
    std::array<std::int32_t, 3> triple;
    std::deque<std::int16_t> queue;
    std::list<std::string> names;
    std::map<std::string, std::int16_t> table;
    std::multimap<std::int32_t, std::string> many;
    std::unordered_map<std::string, std::int32_t> hashed;
    std::set<std::int32_t> set;
    std::tuple<std::int32_t, std::string, double> tuple;
    std::variant<std::uint8_t, cbor::int128, std::string, double> choice;
    cbor::tagged_item<99, std::string> tagged;
    std::unique_ptr<inner> unique;
    std::shared_ptr<inner> shared;
    inner *raw;
    tree nested;
    std::chrono::sys_seconds seconds;
    std::chrono::sys_time<std::chrono::milliseconds> milliseconds;
    std::chrono::utc_time<std::chrono::milliseconds> utc;
    std::chrono::tai_time<std::chrono::milliseconds> tai;
    std::chrono::gps_time<std::chrono::milliseconds> gps;
    std::chrono::file_time<std::chrono::seconds> file;
    std::chrono::zoned_time<std::chrono::seconds> zoned;
    std::chrono::year_month_day day;
    std::chrono::nanoseconds duration;
};

}

CBOR_DEFINE_TYPE_MEMBERS(unit::inner, cbor::untagged, id, name);
CBOR_DEFINE_TYPE_MEMBERS(unit::tree, cbor::untagged, v, kids);
CBOR_DEFINE_TYPE_MEMBERS(unit::ring, cbor::untagged, v, next);
CBOR_DEFINE_TYPE_MEMBERS(unit::every_form, cbor::untagged, flag, small, number, wide, narrow, precise, simple, nothing,
                         text, view, bytes, code, maybe, people, blob, floats, triple, queue, names, table, many,
                         hashed, set, tuple, choice, tagged, unique, shared, raw, nested, seconds, milliseconds, utc,
                         tai, gps, file, zoned, day, duration);

std::size_t every_public_read_of_structs(std::string_view const encoded)
{
    using read = cbor::structs<unit::every_form>;
    auto const owner = std::make_shared<std::string const>(encoded);
    std::shared_ptr<void const> const bytes = owner;
    std::size_t values = read::decode(std::string(encoded)).has_value();
    values += read::decode(owner).has_value();
    values += read::decode(owner, unit::every_form{}).has_value();
    values += read::decode(bytes, std::string_view(*owner)).has_value();
    values += read::decode(bytes, std::string_view(*owner), unit::every_form{}).has_value();
    using read_cycles = cbor::structs<unit::ring>;
    values += read_cycles::decode_cycles(std::string(encoded)).has_value();
    values += read_cycles::decode_cycles(owner).has_value();
    values += read_cycles::decode_cycles(bytes, std::string_view(*owner)).has_value();
    return values;
}
