// The translation unit whose AST the allow list test reads. It calls each public form of the ported headers,
// so every template of them has an instance that the test can see.
#include <cbor/decode.hpp>
#include <cbor/encode.hpp>
#include <cbor/item.hpp>
#include <cbor/item_size.hpp>
#include <cbor/lazy.hpp>
#include <cbor/query.hpp>
#include <cbor/schema.hpp>
#include <cbor/sequence.hpp>
#include <cbor/sequence_reader.hpp>
#include <cbor/structs.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace
{

using namespace cbor::literals;

template <class T>
std::size_t every_scalar_of_a_lazy(cbor::lazy const &node)
{
    return node.get<T>() ? 1 : 0;
}

std::size_t every_public_form_of_a_lazy(cbor::lazy const &node)
{
    std::size_t sizes = node.encoded().size() + static_cast<std::size_t>(node.size().value_or(0)) +
                        (node.empty().value_or(true) ? 1 : 0) +
                        std::to_underlying(node.type().value_or(cbor::type::null));
    sizes += every_scalar_of_a_lazy<std::uint64_t>(node) + every_scalar_of_a_lazy<std::int8_t>(node) +
             every_scalar_of_a_lazy<cbor::uint128>(node) + every_scalar_of_a_lazy<cbor::int128>(node) +
             every_scalar_of_a_lazy<double>(node) + every_scalar_of_a_lazy<float>(node) +
             every_scalar_of_a_lazy<bool>(node) + every_scalar_of_a_lazy<std::nullptr_t>(node) +
             every_scalar_of_a_lazy<cbor::simple_value>(node) + every_scalar_of_a_lazy<std::string>(node) +
             every_scalar_of_a_lazy<std::string_view>(node) +
             every_scalar_of_a_lazy<std::span<std::byte const>>(node) +
             every_scalar_of_a_lazy<cbor::typed_array>(node);
#ifdef __STDCPP_FLOAT128_T__
    sizes += every_scalar_of_a_lazy<std::float128_t>(node);
#endif
    sizes += node.at("a") ? 1 : 0;
    sizes += node.at(0) ? 1 : 0;
    sizes += node.at(std::uint64_t{1}) ? 1 : 0;
    sizes += node.at(cbor::int128{-1}) ? 1 : 0;
    sizes += node.at(cbor::uint128{1}) ? 1 : 0;
    sizes += node.at("h'01'"_edn) ? 1 : 0;
    sizes += node.at("1"_edn) ? 1 : 0;
    sizes += node.to_item() ? 1 : 0;
    if (auto const elements = node.elements()) {
        sizes += static_cast<std::size_t>(elements->size());
        auto element = elements->begin();
        cbor::lazy_elements::iterator const first = element;
        while (element != elements->end()) {
            sizes += (*element) ? 1 : 0;
            ++element;
            sizes += element == first ? 1 : 0;
            if (element != elements->end())
                element++;
        }
    }
    if (auto const entries = node.entries()) {
        sizes += static_cast<std::size_t>(entries->size());
        auto entry = entries->begin();
        cbor::lazy_entries::iterator const first = entry;
        while (entry != entries->end()) {
            sizes += (*entry) ? 1 : 0;
            ++entry;
            sizes += entry == first ? 1 : 0;
            if (entry != entries->end())
                entry++;
        }
    }
    sizes += node.at_path<"$.a[0]">() ? 1 : 0;
    sizes += node.at_path<"$.a", std::int64_t>() ? 1 : 0;
    sizes += node.at_path<"$[0]", double>() ? 1 : 0;
    sizes += node.at_path<"$.a", std::string_view>() ? 1 : 0;
    sizes += node.at_path<"$.a", std::span<std::byte const>>() ? 1 : 0;
    sizes += node.at_path<"$[0]", cbor::typed_array>() ? 1 : 0;
    for (auto const &nodes :
         {node.at_path<"$", cbor::nodelist>(), node.at_path<"$[*]", cbor::nodelist>(),
          node.at_path<"$..a", cbor::nodelist>(), node.at_path<"$[0:2]", cbor::nodelist>(),
          node.at_path<"$[::-1]", cbor::nodelist>(), node.at_path<"$['a', 0, h'01']", cbor::nodelist>(),
          node.at_path<"$[?@.a > 1 && @.b == 'x' || !@.c]", cbor::nodelist>(),
          node.at_path<"$[?length(@) >= 1 && count(@.*) != 0 && value(@..a) <= 1]", cbor::nodelist>(),
          node.at_path<"$[?@ == $[0] || @ < $.a.b || $..c]", cbor::nodelist>()})
        sizes += nodes ? nodes->size() : 0;
    return sizes;
}

std::size_t every_public_form_of_a_path(std::string_view const encoded, std::string_view const path)
{
    auto const owner = std::make_shared<std::string const>(encoded);
    std::size_t sizes = 0;
    sizes += cbor::at_path<"$.a", std::int64_t>(encoded) ? 1 : 0;
    sizes += cbor::at_path<"$[0]", bool>(std::as_bytes(std::span(encoded))) ? 1 : 0;
    sizes += cbor::at_path<"$.a", std::string>(encoded) ? 1 : 0;
    sizes += cbor::at_path<"$.a", std::vector<std::byte>>(encoded) ? 1 : 0;
    sizes += cbor::at_path<"$.a", std::string_view>(owner, encoded) ? 1 : 0;
    sizes += cbor::at_path<"$.a", std::span<std::byte const>>(owner) ? 1 : 0;
    sizes += cbor::at_path<"$.a", cbor::typed_array>(std::string(encoded)) ? 1 : 0;
    if (auto const q = cbor::path::compile<std::int64_t>(path)) {
        sizes += cbor::at_path(encoded, *q) ? 1 : 0;
        sizes += cbor::at_path(std::as_bytes(std::span(encoded)), *q) ? 1 : 0;
    }
    if (auto const q = cbor::path::compile<double>(path))
        sizes += cbor::at_path(encoded, *q) ? 1 : 0;
    if (auto const q = cbor::path::compile<std::string_view>(path)) {
        sizes += cbor::at_path(owner, encoded, *q) ? 1 : 0;
        sizes += cbor::at_path(owner, *q) ? 1 : 0;
        sizes += cbor::at_path(std::string(encoded), *q) ? 1 : 0;
    }
    if (auto const q = cbor::path::compile<std::span<std::byte const>>(path))
        sizes += cbor::at_path(owner, *q) ? 1 : 0;
    if (auto const q = cbor::path::compile<cbor::typed_array>(path))
        sizes += cbor::at_path(owner, *q) ? 1 : 0;
    if (auto const q = cbor::path::compile<cbor::lazy>(path)) {
        cbor::path::query<cbor::lazy> copy = *q;
        cbor::path::query<cbor::lazy> const moved = std::move(copy);
        sizes += cbor::at_path(owner, encoded, moved) ? 1 : 0;
        sizes += cbor::at_path(owner, moved) ? 1 : 0;
    }
    if (auto const q = cbor::path::compile<cbor::nodelist>(path)) {
        if (auto const nodes = cbor::at_path(owner, *q))
            sizes += nodes->size();
        if (auto const root = cbor::lazy::view(owner))
            sizes += root->at_path(*q) ? 1 : 0;
    }
    return sizes;
}

std::size_t every_public_form_of_a_sequence_reader(std::string_view const encoded)
{
    std::size_t sizes = 0;
    cbor::sequence_reader reader;
    reader.feed(encoded);
    reader.feed(std::as_bytes(std::span(encoded)));
    std::string const kept(encoded);
    reader.feed(kept);
    reader.feed(std::string(encoded));
    reader.feed(std::make_shared<std::string const>(encoded));
    while (!reader.empty()) {
        auto const item = reader.next();
        if (!item)
            break;
        sizes += every_public_form_of_a_lazy(*item);
    }
    cbor::sequence_reader moved = std::move(reader);
    reader = std::move(moved);
    return sizes;
}

std::size_t every_public_form_of_an_item(cbor::item const node)
{
    std::size_t sizes =
        std::to_underlying(node.type()) + node.additional_information() + (node == node ? 1 : 0);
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

// A target of cbor::encode that is neither a span nor a container: allocate gives the writer.
struct writer {
    std::string *out;

    std::expected<void, std::errc> append(std::string_view const part)
    {
        out->append(part);
        return {};
    }

    std::expected<void, std::errc> done(std::size_t)
    {
        return {};
    }
};

struct writer_target {
    std::string *out;

    writer allocate(std::size_t)
    {
        return {out};
    }
};

std::size_t every_public_form_of_encode(cbor::owning<cbor::item> const &tree)
{
    std::string text;
    std::vector<std::byte> bytes;
    std::vector<unsigned char> octets;
    std::array<char, 16> narrow{};
    std::array<unsigned char, 16> unsigned_narrow{};
    std::array<std::byte, 16> byte_narrow{};
    std::string through_writer;
    std::size_t sizes = cbor::encode(text, *tree).value_or(0) + cbor::encode(bytes, *tree).value_or(0) +
                        cbor::encode(octets, *tree).value_or(0) + cbor::encode(std::span(narrow), *tree).value_or(0) +
                        cbor::encode(std::span(unsigned_narrow), *tree).value_or(0) +
                        cbor::encode(std::span(byte_narrow), *tree).value_or(0) +
                        cbor::encode(writer_target{&through_writer}, *tree).value_or(0);
    sizes += cbor::encode(*tree).value_or(std::string()).size() + cbor::encode(tree).value_or(std::string()).size();
#if __has_include(<sys/uio.h>)
    if (auto const pieces = cbor::encode_iov(*tree))
        sizes += (*pieces)->size();
    if (auto const pieces = cbor::encode_iov(tree))
        sizes += (*pieces)->size();
#endif
    return sizes;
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
    for (auto const &tree :
         {cbor::decode(encoded), cbor::decode(std::as_bytes(std::span(encoded))),
          cbor::decode_cycles(encoded), cbor::decode_cycles(std::as_bytes(std::span(encoded)))}) {
        if (!tree)
            continue;
        sizes += every_public_form_of_an_item(**tree);
        if (auto const inner = cbor::encoded_cbor_data_item(*tree, **tree))
            sizes += every_public_form_of_an_item(*inner);
        sizes += every_public_form_of_encode(*tree);
    }
    if (auto const root = cbor::lazy::view(owner))
        sizes += every_public_form_of_a_lazy(*root);
    if (auto const root = cbor::lazy::view(owner, std::string_view(*owner)))
        sizes += every_public_form_of_a_lazy(*root);
    if (auto const root = cbor::lazy::adopt(std::string(encoded)))
        sizes += every_public_form_of_a_lazy(*root);
    sizes += every_public_form_of_a_path(encoded, "$.a[?@ > 1]");
    sizes += every_public_form_of_a_sequence_reader(encoded);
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

// The types that cbor::schema reads and writes in this unit: a struct with a number of each width, a text, a fixed
// text, bytes, a fixed array, an optional, a list of records, a list of numbers, a list of fixed structs, a map and
// a variant.
namespace unit
{

struct point {
    std::int16_t x;
    std::int16_t y;
    std::array<std::uint8_t, 2> shade;
};

struct wheel {
    std::uint16_t diameter;
    float pressure;
    bool winter;
    std::string maker;
    std::vector<point> bolts;
};

struct car {
    std::string make;
    std::int32_t balance;
    std::int64_t big;
    double precise;
    bool flag;
    char code[4];
    std::vector<std::uint8_t> blob;
    std::array<std::uint8_t, 4> digest;
    std::array<wheel, 2> spare;
    std::vector<wheel> wheels;
    std::vector<std::uint32_t> numbers;
    std::vector<point> points;
    std::optional<std::uint8_t> owner;
    std::optional<wheel> fifth;
    std::map<std::uint16_t, std::string> owners;
    std::variant<bool, std::int32_t, std::string, wheel> label;
};

}

CBOR_DEFINE_TYPE_MEMBERS(unit::point, cbor::tag{1600}, x, y, shade);
CBOR_DEFINE_TYPE_MEMBERS(unit::wheel, cbor::tag{1601}, diameter, pressure, winter, maker, bolts);
CBOR_DEFINE_TYPE_MEMBERS(unit::car, cbor::tag{1602}, make, balance, big, precise, flag, code, blob, digest, spare,
                         wheels, numbers, points, owner, fifth, owners, label);

namespace
{

template <class Range>
std::size_t every_iterator_of(Range const &range)
{
    std::size_t steps = static_cast<std::size_t>(range.end() - range.begin()) +
                        static_cast<std::size_t>(range.cend() - range.cbegin()) +
                        static_cast<std::size_t>(range.rend() - range.rbegin()) +
                        static_cast<std::size_t>(range.crend() - range.crbegin());
    auto at = range.begin();
    if (at != range.end()) {
        static_cast<void>(*at);
        static_cast<void>(at[0]);
        ++at;
        at++;
        --at;
        at--;
        at += 1;
        at -= 1;
        steps += (at + 1 > at) + (1 + at >= at) + (at - 1 < at) + (at <= at) + (at == at);
    }
    return steps;
}

template <class Numbers>
std::size_t every_public_read_of_a_typed_array_view(Numbers const &numbers)
{
    std::size_t values = numbers.size() + numbers.empty() + every_iterator_of(numbers);
    if (!numbers.empty())
        values += numbers.front() + numbers.back() + numbers[0];
    values += numbers.at(0).value_or(0);
    values += numbers.first(1).has_value() + numbers.last(1).has_value();
    values += Numbers(numbers).first(1).has_value() + Numbers(numbers).last(1).has_value();
    Numbers copy = numbers;
    Numbers moved = std::move(copy);
    copy = moved;
    moved = std::move(copy);
    return values + moved.size();
}

template <class Root>
std::size_t every_public_read_of_an_accessor(Root const &root)
{
    std::size_t values = root.template at_path<"$.make">().value_or(std::string_view()).size();
    values += static_cast<std::size_t>(root.template at_path<"@.balance">().value_or(0));
    values += static_cast<std::size_t>(root.template at_path<"$.big">().value_or(0));
    values += static_cast<std::size_t>(root.template at_path<"$.precise">().value_or(0));
    values += root.template at_path<"$.flag">().value_or(false);
    values += root.template at_path<"$.code">().value_or(std::string_view()).size();
    values += root.template at_path<"$.blob">().value_or(std::string_view()).size();
    values += root.template at_path<"$.blob[1]">().value_or(0);
    values += root.template at_path<"$.blob[]">(0u).value_or(0);
    values += root.template at_path<"$.digest[1]">().value_or(0);
    values += root.template at_path<"$.digest[]">(0u).value_or(0);
    values += root.template at_path<"$.spare[1].diameter">().value_or(0);
    values += static_cast<std::size_t>(root.template at_path<"$.spare[].pressure">(0u).value_or(0));
    values += root.template at_path<"$.spare[0]">().has_value();
    values += root.template at_path<"$.numbers[2]">().value_or(0);
    values += root.template at_path<"$.numbers[]">(0u).value_or(0);
    values += static_cast<std::size_t>(root.template at_path<"$.points[0].x">().value_or(0));
    values += root.template at_path<"$.points[].shade[1]">(0u).value_or(0);
    values += root.template at_path<"$.points[0].shade[]">(0u).value_or(0);
    values += root.template at_path<"$.wheels[0].maker">().value_or(std::string_view()).size();
    values += root.template at_path<"$.wheels[].winter">(0u).value_or(false);
    values += root.template at_path<"$.wheels[0].bolts[0].y">().has_value();
    values += root.template at_path<"$.owner">().value_or(std::optional<std::uint8_t>()).value_or(0);
    if (auto const fifth = root.template at_path<"$.fifth">(); fifth && *fifth)
        values += (*fifth)->template at_path<"@.diameter">().value_or(0);
    if (auto const owners = root.template at_path<"$.owners">())
        values += owners->size();
    if (auto const wheels = root.template at_path<"$.wheels">()) {
        values += wheels->size() + every_iterator_of(*wheels);
        values += wheels->template at_path<"@[0].diameter">().value_or(0);
        values += wheels->template at_path<"$.flag">().value_or(false);
        if (auto const wheel = wheels->template at_path<"@[]">(0u))
            values += wheel->template at_path<"@.maker">().value_or(std::string_view()).size();
        wheels->for_each([&values](auto const &wheel) {
            values += wheel.template at_path<"@.diameter">().value_or(0);
            values += wheel.template at_path<"@.maker">().value_or(std::string_view()).size();
            values += wheel.template at_path<"$.flag">().value_or(false);
            if (auto const bolts = wheel.template at_path<"@.bolts">()) {
                values += bolts->size();
                bolts->for_each([&values](auto const &bolt) {
                    values += static_cast<std::size_t>(bolt.template at_path<"@.x">().value_or(0));
                });
            }
        });
    }
    if (auto const numbers = root.template at_path<"$.numbers">()) {
        values += numbers->size();
        values += numbers->template at_path<"@[1]">().value_or(0);
        values += numbers->template at_path<"@[]">(0u).value_or(0);
    }
    if (auto const numbers = root.template view<"$.numbers">())
        values += every_public_read_of_a_typed_array_view(*numbers);
    if (auto const points = root.template at_path<"$.points">()) {
        values += points->size() + every_iterator_of(*points);
        values += static_cast<std::size_t>(points->template at_path<"@[0].x">().value_or(0));
        if (auto const second = points->template at_path<"@[]">(1u)) {
            values += static_cast<std::size_t>(second->template at_path<"@.y">().value_or(0));
            values += second->template at_path<"@.shade[1]">().value_or(0);
            values += second->template at_path<"$.flag">().value_or(false);
        }
        points->for_each([&values](auto const &dot) {
            values += static_cast<std::size_t>(dot.template at_path<"@.y">().value_or(0));
            values += dot.template at_path<"$.flag">().value_or(false);
        });
    }
    if (auto const label = root.template at_path<"$.label">()) {
        values += label->index();
        values += label->template get<bool>().value_or(false);
        values += static_cast<std::size_t>(label->template get<std::int32_t>().value_or(0));
        values += label->template get<std::string>().value_or(std::string_view()).size();
        if (auto const wheel = label->template get<unit::wheel>())
            values += wheel->template at_path<"@.diameter">().value_or(0);
        auto copy = *label;
        auto moved = std::move(copy);
        copy = moved;
        moved = std::move(copy);
        values += moved.index();
    }
    Root copy = root;
    Root moved = std::move(copy);
    copy = moved;
    moved = std::move(copy);
    return values + moved.template at_path<"$.flag">().value_or(false);
}

template <class Form>
std::size_t every_public_form_of(std::string_view const encoded)
{
    auto const owner = std::make_shared<std::string const>(encoded);
    std::shared_ptr<void const> const bytes = owner;
    std::size_t values = Form::decode(std::string(encoded)).has_value();
    values += Form::decode(owner).has_value();
    values += Form::decode(owner, unit::car{}).has_value();
    values += Form::decode(bytes, std::string_view(*owner)).has_value();
    values += Form::decode(bytes, std::string_view(*owner), unit::car{}).has_value();
    values += Form::unverified_decode(std::string(encoded)).has_value();
    values += Form::unverified_decode(owner).has_value();
    values += Form::unverified_decode(owner, unit::car{}).has_value();
    values += Form::unverified_decode(bytes, std::string_view(*owner)).has_value();
    values += Form::unverified_decode(bytes, std::string_view(*owner), unit::car{}).has_value();
    if (auto const root = Form::adopt(std::string(encoded)))
        values += every_public_read_of_an_accessor(*root);
    if (auto const root = Form::unverified_adopt(std::string(encoded)))
        values += every_public_read_of_an_accessor(*root);
    values += Form::view(owner).has_value() + Form::view(bytes, std::string_view(*owner)).has_value();
    values += Form::unverified_view(owner).has_value() +
              Form::unverified_view(bytes, std::string_view(*owner)).has_value();
    values += static_cast<std::size_t>(Form::template at_path<"$.balance">(encoded).value_or(0));
    values += Form::template at_path<"$.wheels[].diameter">(encoded, 0u).value_or(0);
    values += Form::template at_path<"$.numbers[1]">(encoded).value_or(0);
    values += static_cast<std::size_t>(Form::template at_path<"$.points[0].x">(encoded).value_or(0));
    values += Form::template at_path<"$.owner">(encoded).value_or(std::optional<std::uint8_t>()).value_or(0);
    values += Form::template at_path<"$.digest[1]">(encoded).value_or(0);
    values += static_cast<std::size_t>(Form::template unverified_at_path<"$.balance">(encoded).value_or(0));
    values += Form::template unverified_at_path<"$.wheels[].diameter">(encoded, 0u).value_or(0);
    if (auto const written = Form::encode(unit::car{}))
        values += written->size();
    std::string target;
    values += Form::encode(target, unit::car{}).value_or(0);
    return values;
}

}

std::size_t every_public_form_of_schema(std::string_view const encoded)
{
    using form = cbor::schema<unit::car>;
    return every_public_form_of<form>(encoded) + every_public_form_of<cbor::static_dictionary<unit::car>>(encoded) +
           form::fixed_size() + form::description().size() + form::member_offset<&unit::car::balance>();
}

// Each public form that writes a C++ value: into a new std::string, after the bytes of a std::string, into a span
// and into a writer, with and without the marks of a cycle, and as text.
std::size_t every_public_write_of_structs(unit::every_form const &value, unit::ring const &first)
{
    std::string text;
    std::array<char, 64> narrow{};
    std::string through_writer;
    std::size_t sizes = cbor::encode(value).value_or(std::string()).size() + cbor::encode(text, value).value_or(0) +
                        cbor::encode(std::span<char>(narrow), value).value_or(0) +
                        cbor::encode(writer_target{&through_writer}, value).value_or(0);
    sizes += cbor::encode_cycles(first).value_or(std::string()).size() + cbor::encode_cycles(text, first).value_or(0) +
             cbor::encode_cycles(std::span<char>(narrow), first).value_or(0) +
             cbor::encode_cycles(writer_target{&through_writer}, first).value_or(0);
    sizes += cbor::to_edn(value).value_or(std::string()).size();
    return sizes;
}
