// The calls that the oracle compares, written once. old.cpp includes this file with the library of commit
// 200bd3b0 behind the name cbor, and oracle.cpp includes it with the library of this tree. So both sides make
// the same calls, and a difference comes from the library.
#include <cbor/decode.hpp>
#include <cbor/diagnostic_notation.hpp>
#include <cbor/dom.hpp>
#include <cbor/encode.hpp>
#include <cbor/item_size.hpp>
#include <cbor/schema.hpp>
#include <cbor/sequence.hpp>
#include <cbor/structs.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdfloat>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "oracle.hpp"

// The types that cbor::structs and cbor::schema read here. record and inner are the types of fuzz/structs.hpp,
// and vehicle, numbers and garage are the types of fuzz/schema.hpp, so the corpus holds inputs that the fuzzer
// found for them. The other types take the forms that test/structs.cpp and test/structs/pointers.cpp read: a
// variant with a bignum, pointers, a type that holds itself, a typed array, the containers and the clocks.
namespace oracle_types
{
namespace
{

struct inner {
    std::int32_t id;
    std::string name;
};

struct record {
    std::int64_t number;
    std::uint8_t small;
    bool flag;
    double wide;
    float narrow;
    std::string text;
    std::vector<std::int32_t> list;
    std::optional<std::string> maybe;
    std::map<std::string, std::int16_t> table;
    std::array<std::uint16_t, 2> pair;
    inner nested;
    std::vector<inner> people;
};

struct tree {
    std::int32_t v;
    std::vector<tree> kids;
};

struct linked {
    std::int32_t v;
    std::unique_ptr<linked> next;
    std::shared_ptr<inner> shared;
};

struct ring {
    std::int32_t v;
    ring *next;
};

struct views {
    std::string_view text;
    std::span<std::byte const> bytes;
    char code[8];
    cbor::simple_value simple;
    std::nullptr_t nothing;
    std::optional<std::int64_t> maybe;
};

struct containers {
    std::vector<std::uint8_t> blob;
    std::vector<float> floats;
    std::array<std::int32_t, 3> triple;
    std::map<std::string, std::vector<std::int32_t>> lists;
    std::multimap<std::int32_t, std::string> many;
    std::set<std::int32_t> set;
    std::tuple<std::int32_t, std::string, double> tuple;
    std::variant<std::uint8_t, cbor::int128, std::string, double> choice;
    cbor::int128 wide;
    cbor::uint128 wider;
    cbor::tagged_item<99, std::string> tagged;
};

struct clocks {
    std::chrono::sys_seconds seconds;
    std::chrono::sys_time<std::chrono::milliseconds> milliseconds;
    std::chrono::utc_time<std::chrono::milliseconds> utc;
    std::chrono::tai_time<std::chrono::milliseconds> tai;
    std::chrono::gps_time<std::chrono::milliseconds> gps;
    std::chrono::year_month_day day;
    std::chrono::nanoseconds duration;
};

enum class shade : std::uint8_t { dark, light };

struct tire {
    std::uint16_t diameter;
    float airPressure;
    bool snowTires;
};

struct engine {
    std::uint16_t horsepower;
    std::int32_t torque;
    bool usesGas;
};

struct vehicle {
    std::string make;
    std::int32_t balance;
    std::array<tire, 2> spare;
    std::vector<tire> wheels;
    engine motor;
    char code[4];
    std::array<std::byte, 4> mac;
    shade tone;
    std::optional<std::uint8_t> owner;
    std::vector<std::string> names;
    std::int64_t big;
    double d;
    bool flag;
};

struct numbers {
    std::int8_t i8;
    std::uint8_t u8;
    std::int16_t i16;
    std::uint16_t u16;
    std::int32_t i32;
    std::uint32_t u32;
    std::int64_t i64;
    std::uint64_t u64;
    cbor::int128 i128;
    cbor::uint128 u128;
    std::float16_t f16;
    float f32;
    double f64;
    std::array<std::int16_t, 3> fixed;
    std::vector<std::uint32_t> list;
    std::vector<std::vector<std::int8_t>> nested;
    std::optional<std::int64_t> maybe;
};

struct machine {
    std::string maker;
};

struct sedan : machine {
    std::uint8_t doors;
};

struct truck : machine {
    std::vector<tire> axles;
};

struct garage {
    std::vector<vehicle> cars;
    std::map<std::uint16_t, std::string> owners;
    std::map<std::int32_t, tire> stock;
    std::vector<std::uint8_t> blob;
    std::string note;
    std::variant<sedan, truck> parked;
    std::variant<bool, std::int32_t, double, std::string> label;
};

}
}

CBOR_DEFINE_TYPE_MEMBERS(oracle_types::inner, cbor::untagged, id, name);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::record, cbor::untagged, number, small, flag, wide, narrow, text, list, maybe,
                         table, pair, nested, people);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::tree, cbor::untagged, v, kids);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::linked, cbor::untagged, v, next, shared);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::ring, cbor::untagged, v, next);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::views, cbor::untagged, text, bytes, code, simple, nothing, maybe);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::containers, cbor::untagged, blob, floats, triple, lists, many, set, tuple,
                         choice, wide, wider, tagged);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::clocks, cbor::untagged, seconds, milliseconds, utc, tai, gps, day, duration);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::tire, cbor::tag{1500}, diameter, airPressure, snowTires);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::engine, cbor::tag{1501}, horsepower, torque, usesGas);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::vehicle, cbor::tag{1502}, make, balance, spare, wheels, motor, code, mac, tone,
                         owner, names, big, d, flag);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::numbers, cbor::tag{1503}, i8, u8, i16, u16, i32, u32, i64, u64, i128, u128, f16,
                         f32, f64, fixed, list, nested, maybe);
CBOR_DEFINE_TYPE_MEMBERS(oracle_types::garage, cbor::tag{1504}, cars, owners, stock, blob, note, parked, label);
CBOR_DEFINE_DERIVED_TYPE_MEMBERS(oracle_types::sedan, oracle_types::machine, cbor::tag{1505}, maker, doors);
CBOR_DEFINE_DERIVED_TYPE_MEMBERS(oracle_types::truck, oracle_types::machine, cbor::tag{1506}, maker, axles);

namespace
{

oracle::reading read_item_size(std::string_view const encoded)
{
    try {
        auto const size = cbor::item_size(encoded);
        if (!size)
            return {static_cast<int>(size.error()), 0, false};
        return {0, *size, false};
    } catch (std::exception const &) {
        return {0, 0, true};
    }
}

oracle::sequence_reading read_sequence(std::string_view const encoded)
{
    try {
        auto const owner = std::make_shared<std::string const>(encoded);
        oracle::sequence_reading read{};
        for (auto const item : cbor::sequence(owner)) {
            if (!item) {
                read.error = static_cast<int>(item.error());
                break;
            }
            ++read.items;
            read.bytes += item->size();
        }
        return read;
    } catch (std::exception const &) {
        return {0, 0, 0, true};
    }
}

// The count that an encode gave, or the negative number of its error.
template <class Written>
long long count_or_error(Written const &written)
{
    return written ? static_cast<long long>(*written) : -static_cast<long long>(written.error());
}

// Writes a tree into each output of cbor::encode that is not a new std::string, and into the pieces of
// cbor::encode_iov. A span has its own buffer of the exact size, so the sanitizer sees a write past it. The byte
// after a span that is too short is not part of the comparison: a failed encode says nothing about the bytes
// that it wrote before it failed.
void read_other_outputs(cbor::item const root, oracle::tree_reading &read)
{
    std::string after = "kept";
    read.appended = count_or_error(cbor::encode(after, root));
    read.outputs = after;
    std::vector<std::byte> bytes;
    read.into_vector = count_or_error(cbor::encode(bytes, root));
    for (std::byte const b : bytes)
        read.outputs.push_back(static_cast<char>(b));
    std::vector<unsigned char> exact(read.encoded.size());
    read.into_exact_span = count_or_error(cbor::encode(std::span(exact), root));
    if (read.into_exact_span >= 0)
        read.outputs.append(exact.begin(), exact.end());
    std::vector<char> narrow(read.encoded.empty() ? 0 : read.encoded.size() - 1);
    read.into_short_span = count_or_error(cbor::encode(std::span(narrow), root));
    read.into_empty_span = count_or_error(cbor::encode(std::span<std::byte>(), root));
    auto const pieces = cbor::encode_iov(root);
    if (!pieces) {
        read.error_of_pieces = -static_cast<long long>(pieces.error());
        return;
    }
    for (iovec const &piece : **pieces)
        read.pieces.append(static_cast<char const *>(piece.iov_base), piece.iov_len);
}

// The pieces of the overload of cbor::encode_iov that refers to the long strings of the tree.
template <class Owner>
void read_pieces_of_owner(Owner const &owner, oracle::tree_reading &read)
{
    auto const pieces = cbor::encode_iov(owner);
    if (!pieces) {
        read.error_of_pieces_of_owner = -static_cast<long long>(pieces.error());
        return;
    }
    for (iovec const &piece : **pieces)
        read.pieces_of_owner.append(static_cast<char const *>(piece.iov_base), piece.iov_len);
}

oracle::tree_reading a_throw()
{
    oracle::tree_reading read{};
    read.threw = true;
    return read;
}

// Reads a tree that a decode gave into the two forms of its value.
template <class Tree>
oracle::tree_reading read_tree(Tree const &tree)
{
    oracle::tree_reading read{};
    if (!tree) {
        read.error = static_cast<int>(tree.error());
        return read;
    }
    auto const edn = cbor::to_edn(*tree);
    if (edn)
        read.edn = *edn;
    else
        read.error_of_edn = static_cast<int>(edn.error());
    auto const encoded = cbor::encode(*tree);
    if (encoded)
        read.encoded = *encoded;
    else
        read.error_of_encode = static_cast<int>(encoded.error());
    read_other_outputs(**tree, read);
    read_pieces_of_owner(*tree, read);
    return read;
}

oracle::tree_reading read_decode(std::string_view const encoded)
{
    try {
        return read_tree(cbor::decode(encoded));
    } catch (std::exception const &) {
        return a_throw();
    }
}

oracle::tree_reading read_decode_cycles(std::string_view const encoded)
{
    try {
        return read_tree(cbor::decode_cycles(encoded));
    } catch (std::exception const &) {
        return a_throw();
    }
}

oracle::tree_reading read_parse_edn(std::string_view const text)
{
    try {
        return read_tree(cbor::parse_edn(text));
    } catch (std::exception const &) {
        return a_throw();
    }
}

// Writes a value into the outputs that are not a new std::string: after the bytes that a std::string already
// holds, into a span of the exact size, into a span that is one byte too short and into a span of no bytes. The
// text holds the count or the error of each and the bytes that the first two wrote. A span has its own buffer of
// the exact size, so the sanitizer sees a write past it.
template <class Into>
std::string other_outputs(std::size_t const size, Into const &into)
{
    std::string after = "kept";
    std::string report = std::to_string(count_or_error(into(after))) + ' ';
    std::vector<char> exact(size);
    report += std::to_string(count_or_error(into(std::span<char>(exact)))) + ' ';
    std::vector<char> narrow(size == 0 ? 0 : size - 1);
    report += std::to_string(count_or_error(into(std::span<char>(narrow)))) + ' ';
    report += std::to_string(count_or_error(into(std::span<char>()))) + ' ';
    return report + after + std::string(exact.begin(), exact.end());
}

// A value that a decode gave is compared by the bytes that the encoder of the same library writes for it. The
// write path of both libraries is the same code, so equal bytes say equal values. An error of the encoder is
// shown as a negative number, so that it does not meet an error of the decoder.
template <class Written, class Into>
oracle::value_reading value_as_bytes(Written const &written, Into const &into)
{
    if (!written)
        return {-static_cast<int>(written.error()), {}, false, {}};
    return {0, *written, false, other_outputs(written->size(), into)};
}

template <class T>
oracle::value_reading read_structs(std::string_view const encoded)
{
    try {
        auto const value = cbor::structs<T>::decode(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false, {}};
        return value_as_bytes(cbor::encode<T>(**value),
                              [&value](auto &&out) { return cbor::encode<T>(out, **value); });
    } catch (std::exception const &) {
        return {0, {}, true, {}};
    }
}

template <class T>
oracle::value_reading read_structs_cycles(std::string_view const encoded)
{
    try {
        auto const value = cbor::structs<T>::decode_cycles(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false, {}};
        return value_as_bytes(cbor::encode_cycles<T>(**value),
                              [&value](auto &&out) { return cbor::encode_cycles<T>(out, **value); });
    } catch (std::exception const &) {
        return {0, {}, true, {}};
    }
}

template <class T>
oracle::value_reading read_schema(std::string_view const encoded)
{
    try {
        auto const value = cbor::schema<T>::decode(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false, {}};
        return value_as_bytes(cbor::schema<T>::encode(**value),
                              [&value](auto &&out) { return cbor::schema<T>::encode(out, **value); });
    } catch (std::exception const &) {
        return {0, {}, true, {}};
    }
}

template <class T>
oracle::value_reading read_schema_unverified(std::string_view const encoded)
{
    try {
        auto const value = cbor::schema<T>::unverified_decode(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false, {}};
        return value_as_bytes(cbor::schema<T>::encode(**value),
                              [&value](auto &&out) { return cbor::schema<T>::encode(out, **value); });
    } catch (std::exception const &) {
        return {0, {}, true, {}};
    }
}

// Writes what one read of an accessor gave: a number, a bool or an enum as the bytes of its object, a text as
// its characters, an absent optional as "none", an accessor as "accessor", and an error as its number after '!'.
template <class V>
void write_value(std::string &text, V const &value)
{
    if constexpr (std::is_convertible_v<V const &, std::string_view>) {
        text += std::string_view(value);
    } else if constexpr (std::is_arithmetic_v<V> || std::is_enum_v<V>) {
        for (std::byte const part : std::as_bytes(std::span(&value, 1)))
            text += std::format("{:02x}", std::to_integer<unsigned>(part));
    } else if constexpr (requires { value.has_value(); }) {
        if (value)
            write_value(text, *value);
        else
            text += "none";
    } else {
        text += "accessor";
    }
}

template <class Read>
void note(std::string &text, Read const &read)
{
    if (read)
        write_value(text, *read);
    else
        text += std::format("!{}", static_cast<int>(read.error()));
    text += ';';
}

// An index inside a list, the index after its last element, and an index far outside.
constexpr std::array<std::size_t, 3> indexes_of_a_read{0, 1, 1000};

template <class Root>
void read_a_vehicle(std::string &text, Root const &root)
{
    note(text, root.template at_path<"@.make">());
    note(text, root.template at_path<"@.balance">());
    note(text, root.template at_path<"@.spare[0].diameter">());
    note(text, root.template at_path<"@.spare[1].snowTires">());
    note(text, root.template at_path<"@.motor.horsepower">());
    note(text, root.template at_path<"@.motor.torque">());
    note(text, root.template at_path<"@.motor.usesGas">());
    note(text, root.template at_path<"@.code">());
    note(text, root.template at_path<"@.mac">());
    note(text, root.template at_path<"@.mac[2]">());
    note(text, root.template at_path<"@.tone">());
    note(text, root.template at_path<"@.owner">());
    note(text, root.template at_path<"@.big">());
    note(text, root.template at_path<"@.d">());
    note(text, root.template at_path<"@.flag">());
    for (std::size_t const index : indexes_of_a_read) {
        note(text, root.template at_path<"@.spare[].airPressure">(index));
        note(text, root.template at_path<"@.mac[]">(index));
        note(text, root.template at_path<"@.wheels[].diameter">(index));
        note(text, root.template at_path<"@.wheels[].airPressure">(index));
        note(text, root.template at_path<"@.names[]">(index));
    }
    auto const motor = root.template at_path<"@.motor">();
    note(text, motor);
    if (motor)
        note(text, motor->template at_path<"@.torque">());
    auto const names = root.template at_path<"@.names">();
    note(text, names);
    if (names) {
        text += std::format("{};", names->size());
        note(text, names->template at_path<"@[0]">());
    }
    auto const wheels = root.template at_path<"@.wheels">();
    note(text, wheels);
    if (!wheels)
        return;
    text += std::format("{};", wheels->size());
    for (std::size_t const index : indexes_of_a_read) {
        auto const wheel = wheels->template at_path<"@[]">(index);
        note(text, wheel);
        if (wheel)
            note(text, wheel->template at_path<"@.snowTires">());
    }
    for (auto at = wheels->begin(); at != wheels->end(); ++at) {
        auto const wheel = *at;
        note(text, wheel.template at_path<"@.diameter">());
    }
    wheels->for_each([&text](auto const &wheel) {
        note(text, wheel.template at_path<"@.airPressure">());
        note(text, wheel.template at_path<"@.snowTires">());
    });
}

template <class Root>
void read_numbers(std::string &text, Root const &root)
{
    note(text, root.template at_path<"$.i8">());
    note(text, root.template at_path<"$.u8">());
    note(text, root.template at_path<"$.i16">());
    note(text, root.template at_path<"$.u16">());
    note(text, root.template at_path<"$.i32">());
    note(text, root.template at_path<"$.u32">());
    note(text, root.template at_path<"$.i64">());
    note(text, root.template at_path<"$.u64">());
    note(text, root.template at_path<"$.i128">());
    note(text, root.template at_path<"$.u128">());
    note(text, root.template at_path<"$.f16">());
    note(text, root.template at_path<"$.f32">());
    note(text, root.template at_path<"$.f64">());
    note(text, root.template at_path<"$.fixed[1]">());
    note(text, root.template at_path<"$.maybe">());
    note(text, root.template at_path<"$.nested[0][1]">());
    for (std::size_t const index : indexes_of_a_read) {
        note(text, root.template at_path<"$.fixed[]">(index));
        note(text, root.template at_path<"$.list[]">(index));
        note(text, root.template at_path<"$.nested[][]">(index, index));
        auto const inner = root.template at_path<"$.nested[]">(index);
        note(text, inner);
        if (inner) {
            text += std::format("{};", inner->size());
            note(text, inner->template at_path<"@[0]">());
        }
    }
    auto const nested = root.template at_path<"$.nested">();
    note(text, nested);
    if (nested)
        text += std::format("{};", nested->size());
    auto const list = root.template at_path<"$.list">();
    note(text, list);
    if (list) {
        text += std::format("{};", list->size());
        for (std::size_t const index : indexes_of_a_read)
            note(text, list->template at_path<"@[]">(index));
    }
    auto const view = root.template view<"$.list">();
    note(text, view);
    if (!view)
        return;
    text += std::format("{};{};", view->size(), view->empty());
    for (std::size_t const index : indexes_of_a_read) {
        note(text, view->at(index));
        auto const first = view->first(index);
        note(text, first);
        if (first)
            text += std::format("{};", first->size());
        auto const last = view->last(index);
        note(text, last);
        if (last && !last->empty())
            text += std::format("{};{};{};", last->front(), last->back(), (*last)[0]);
    }
    for (std::uint32_t const number : *view)
        text += std::format("{};", number);
    for (auto at = view->rbegin(); at != view->rend(); ++at)
        text += std::format("{};", *at);
}

template <class Root>
void read_a_garage(std::string &text, Root const &root)
{
    note(text, root.template at_path<"$.note">());
    note(text, root.template at_path<"$.blob">());
    for (std::size_t const index : indexes_of_a_read) {
        note(text, root.template at_path<"$.blob[]">(index));
        note(text, root.template at_path<"$.cars[].motor.torque">(index));
        note(text, root.template at_path<"$.cars[].wheels[].diameter">(index, index));
        note(text, root.template at_path<"$.cars[].names[]">(index, index));
    }
    auto const owners = root.template at_path<"$.owners">();
    note(text, owners);
    if (owners)
        text += std::format("{};", owners->size());
    auto const stock = root.template at_path<"$.stock">();
    note(text, stock);
    if (stock)
        text += std::format("{};", stock->size());
    auto const parked = root.template at_path<"$.parked">();
    note(text, parked);
    if (parked) {
        text += std::format("{};", parked->index());
        auto const sedan = parked->template get<oracle_types::sedan>();
        note(text, sedan);
        if (sedan) {
            note(text, sedan->template at_path<"@.maker">());
            note(text, sedan->template at_path<"@.doors">());
        }
        auto const truck = parked->template get<oracle_types::truck>();
        note(text, truck);
        if (truck) {
            note(text, truck->template at_path<"@.maker">());
            note(text, truck->template at_path<"@.axles[0].diameter">());
            note(text, truck->template at_path<"$.note">());
        }
    }
    auto const label = root.template at_path<"$.label">();
    note(text, label);
    if (label) {
        text += std::format("{};", label->index());
        note(text, label->template get<bool>());
        note(text, label->template get<std::int32_t>());
        note(text, label->template get<double>());
        note(text, label->template get<std::string>());
    }
    auto const cars = root.template at_path<"$.cars">();
    note(text, cars);
    if (!cars)
        return;
    text += std::format("{};", cars->size());
    for (std::size_t const index : indexes_of_a_read) {
        auto const car = cars->template at_path<"@[]">(index);
        note(text, car);
        if (car)
            read_a_vehicle(text, *car);
    }
    for (auto at = cars->begin(); at != cars->end(); ++at) {
        auto const car = *at;
        note(text, car.template at_path<"@.big">());
    }
    cars->for_each([&text](auto const &car) {
        note(text, car.template at_path<"@.make">());
        note(text, car.template at_path<"@.owner">());
        note(text, car.template at_path<"$.note">());
        auto const motor = car.template at_path<"@.motor">();
        note(text, motor);
        auto const wheels = car.template at_path<"@.wheels">();
        note(text, wheels);
        if (wheels) {
            text += std::format("{};", wheels->size());
            wheels->for_each([&text](auto const &wheel) { note(text, wheel.template at_path<"@.diameter">()); });
        }
    });
}

template <class Root>
void read_through(std::string &text, Root const &root)
{
    if (!root) {
        note(text, root);
        return;
    }
    if constexpr (requires { root->template at_path<"$.make">(); }) {
        read_a_vehicle(text, *root);
        auto const motor = root->template at_path<"$.motor">();
        if (motor)
            note(text, motor->template at_path<"$.flag">());
    } else if constexpr (requires { root->template at_path<"$.i8">(); }) {
        read_numbers(text, *root);
    } else {
        read_a_garage(text, *root);
    }
}

// Reads a message of T through adopt, through both forms of view and through at_path, with the checks of the
// verified form or without them. The text holds each value and each error in the order of the reads.
template <class T, bool Verified>
oracle::value_reading read_schema_accessors(std::string_view const encoded)
{
    using form = cbor::schema<T>;
    try {
        auto const owner = std::make_shared<std::string const>(encoded);
        std::shared_ptr<void const> const bytes = owner;
        std::string text;
        if constexpr (Verified) {
            read_through(text, form::adopt(std::string(encoded)));
            read_through(text, form::view(owner));
            read_through(text, form::view(bytes, std::string_view(*owner)));
        } else {
            read_through(text, form::unverified_adopt(std::string(encoded)));
            read_through(text, form::unverified_view(owner));
            read_through(text, form::unverified_view(bytes, std::string_view(*owner)));
        }
        for (std::size_t const index : indexes_of_a_read) {
            if constexpr (std::same_as<T, oracle_types::vehicle>) {
                if constexpr (Verified) {
                    note(text, form::template at_path<"$.balance">(encoded));
                    note(text, form::template at_path<"$.motor.torque">(encoded));
                    note(text, form::template at_path<"$.owner">(encoded));
                    note(text, form::template at_path<"$.mac[]">(encoded, index));
                    note(text, form::template at_path<"$.wheels[].diameter">(encoded, index));
                } else {
                    note(text, form::template unverified_at_path<"$.balance">(encoded));
                    note(text, form::template unverified_at_path<"$.motor.torque">(encoded));
                    note(text, form::template unverified_at_path<"$.owner">(encoded));
                    note(text, form::template unverified_at_path<"$.mac[]">(encoded, index));
                    note(text, form::template unverified_at_path<"$.wheels[].diameter">(encoded, index));
                }
            } else if constexpr (std::same_as<T, oracle_types::numbers>) {
                if constexpr (Verified) {
                    note(text, form::template at_path<"$.i128">(encoded));
                    note(text, form::template at_path<"$.f16">(encoded));
                    note(text, form::template at_path<"$.maybe">(encoded));
                    note(text, form::template at_path<"$.fixed[]">(encoded, index));
                    note(text, form::template at_path<"$.list[]">(encoded, index));
                    note(text, form::template at_path<"$.nested[][]">(encoded, index, index));
                } else {
                    note(text, form::template unverified_at_path<"$.i128">(encoded));
                    note(text, form::template unverified_at_path<"$.f16">(encoded));
                    note(text, form::template unverified_at_path<"$.maybe">(encoded));
                    note(text, form::template unverified_at_path<"$.fixed[]">(encoded, index));
                    note(text, form::template unverified_at_path<"$.list[]">(encoded, index));
                    note(text, form::template unverified_at_path<"$.nested[][]">(encoded, index, index));
                }
            } else {
                if constexpr (Verified) {
                    note(text, form::template at_path<"$.blob[]">(encoded, index));
                    note(text, form::template at_path<"$.cars[].big">(encoded, index));
                    note(text, form::template at_path<"$.cars[].wheels[].snowTires">(encoded, index, index));
                } else {
                    note(text, form::template unverified_at_path<"$.blob[]">(encoded, index));
                    note(text, form::template unverified_at_path<"$.cars[].big">(encoded, index));
                    note(text, form::template unverified_at_path<"$.cars[].wheels[].snowTires">(encoded, index, index));
                }
            }
        }
        return {0, text, false, {}};
    } catch (std::exception const &) {
        return {0, {}, true, {}};
    }
}

template <class T>
std::string written_by_structs(T const &value)
{
    return cbor::encode<T>(value).value();
}

template <class T>
std::string written_by_schema(T const &value)
{
    return cbor::schema<T>::encode(value).value();
}

// One kind of read: its name for a message, the read, and a message of that kind that the encoder wrote. The
// oracle reads every input with every kind, and it reads the message of a kind cut and changed with that kind.
struct kind_of_read {
    char const *name;
    oracle::value_reading (*read)(std::string_view);
    std::string (*message)();
    // A read through the accessors gives the text of its values and not the message.
    bool gives_a_text = false;
};

using namespace std::chrono_literals;

oracle_types::record const a_record{-5, 7, true, 1.5, 2.5F, "text", {1, -2, 300000}, "maybe", {{"k", 1}, {"l", -2}},
                                    {3, 4}, {9, "inner"}, {{1, "a"}, {2, "b"}}};

oracle_types::vehicle a_vehicle()
{
    return {"make", -7, {{{16, 2.5F, true}, {17, 3.5F, false}}}, {{18, 1.5F, false}}, {200, -300, true},
            {'a', 'b', 'c', 'd'}, {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}}, oracle_types::shade::light,
            5, {"one", "two"}, -1234567890123, 0.25, true};
}

oracle_types::numbers const some_numbers{-1, 2, -300, 400, -70000, 80000, -5000000000, 6000000000, -7, 8, 1.5F16,
                                         2.5F, 3.5, {1, -2, 3}, {4, 5, 6}, {{1, 2}, {-3}}, -9};

inline const std::array kinds_of_read{
    kind_of_read{"structs record", read_structs<oracle_types::record>, [] { return written_by_structs(a_record); }},
    kind_of_read{"structs tree", read_structs<oracle_types::tree>,
                 [] { return written_by_structs(oracle_types::tree{1, {{2, {{3, {}}}}, {4, {}}}}); }},
    kind_of_read{"structs linked", read_structs<oracle_types::linked>,
                 [] {
                     oracle_types::linked value{1, std::make_unique<oracle_types::linked>(), nullptr};
                     value.next->v = 2;
                     value.next->shared = std::make_shared<oracle_types::inner>(3, "shared");
                     return written_by_structs(value);
                 }},
    kind_of_read{"structs ring with cycles", read_structs_cycles<oracle_types::ring>,
                 [] {
                     oracle_types::ring first{1, nullptr};
                     oracle_types::ring second{2, &first};
                     first.next = &second;
                     return cbor::encode_cycles<oracle_types::ring>(first).value();
                 }},
    kind_of_read{"structs views", read_structs<oracle_types::views>,
                 [] {
                     static constexpr std::array<std::byte, 3> bytes{std::byte{1}, std::byte{2}, std::byte{3}};
                     return written_by_structs(oracle_types::views{"view", bytes, "code", cbor::simple_value{99},
                                                                   nullptr, -4});
                 }},
    kind_of_read{"structs containers", read_structs<oracle_types::containers>,
                 [] {
                     return written_by_structs(oracle_types::containers{
                         {1, 2, 3},
                         {1.5F, -2.5F},
                         {7, -8, 9},
                         {{"a", {1, 2}}, {"b", {}}},
                         {{1, "x"}, {1, "y"}, {2, "z"}},
                         {5, 6},
                         {1, "two", 3.0},
                         cbor::int128{1} << 100,
                         -(cbor::int128{1} << 90),
                         cbor::uint128{1} << 120,
                         {"tagged"}});
                 }},
    kind_of_read{"structs clocks", read_structs<oracle_types::clocks>,
                 [] {
                     using namespace std::chrono;
                     return written_by_structs(oracle_types::clocks{
                         sys_seconds{1700000000s}, sys_time<milliseconds>{1700000000005ms},
                         utc_time<milliseconds>{1700000000005ms}, tai_time<milliseconds>{1700000000005ms},
                         gps_time<milliseconds>{1250ms}, year_month_day{2024y / 2 / 29}, 1500ns});
                 }},
    kind_of_read{"structs double", read_structs<double>, [] { return written_by_structs(1.1); }},
    kind_of_read{"structs float", read_structs<float>, [] { return written_by_structs(1.5F); }},
    kind_of_read{"structs vector of string", read_structs<std::vector<std::string>>,
                 [] { return written_by_structs(std::vector<std::string>{"a", "bc"}); }},
    kind_of_read{"structs sys_seconds", read_structs<std::chrono::sys_seconds>,
                 [] { return written_by_structs(std::chrono::sys_seconds{1700000000s}); }},
    kind_of_read{"structs sys_time of nanoseconds", read_structs<std::chrono::sys_time<std::chrono::nanoseconds>>,
                 [] {
                     return written_by_structs(std::chrono::sys_time<std::chrono::nanoseconds>{1700000000000000005ns});
                 }},
    kind_of_read{"structs sys_time of double", read_structs<std::chrono::sys_time<std::chrono::duration<double>>>,
                 [] {
                     return written_by_structs(
                         std::chrono::sys_time<std::chrono::duration<double>>{std::chrono::duration<double>{1.5}});
                 }},
    kind_of_read{"structs sys_days", read_structs<std::chrono::sys_days>,
                 [] { return written_by_structs(std::chrono::sys_days{std::chrono::days{19000}}); }},
    kind_of_read{"structs zoned_time", read_structs<std::chrono::zoned_time<std::chrono::seconds>>,
                 [] {
                     return written_by_structs(std::chrono::zoned_time<std::chrono::seconds>{
                         "UTC", std::chrono::sys_seconds{1700000000s}});
                 }},
    kind_of_read{"structs file_time", read_structs<std::chrono::file_time<std::chrono::seconds>>,
                 [] { return written_by_structs(std::chrono::file_time<std::chrono::seconds>{1700000000s}); }},
    kind_of_read{"structs milliseconds", read_structs<std::chrono::milliseconds>,
                 [] { return written_by_structs(std::chrono::milliseconds{1500}); }},
    kind_of_read{"structs duration of double", read_structs<std::chrono::duration<double>>,
                 [] { return written_by_structs(std::chrono::duration<double>{1.5}); }},
    kind_of_read{"schema vehicle", read_schema<oracle_types::vehicle>, [] { return written_by_schema(a_vehicle()); }},
    kind_of_read{"schema vehicle unverified", read_schema_unverified<oracle_types::vehicle>,
                 [] { return written_by_schema(a_vehicle()); }},
    kind_of_read{"schema numbers", read_schema<oracle_types::numbers>,
                 [] { return written_by_schema(some_numbers); }},
    kind_of_read{"schema numbers unverified", read_schema_unverified<oracle_types::numbers>,
                 [] { return written_by_schema(some_numbers); }},
    kind_of_read{"schema garage", read_schema<oracle_types::garage>,
                 [] {
                     return written_by_schema(oracle_types::garage{
                         {a_vehicle(), a_vehicle()},
                         {{1, "one"}, {2, "two"}},
                         {{-1, {15, 1.0F, true}}},
                         {1, 2, 3},
                         "note",
                         oracle_types::truck{{"maker"}, {{19, 4.5F, false}}},
                         std::string("label")});
                 }},
    kind_of_read{"schema garage unverified", read_schema_unverified<oracle_types::garage>,
                 [] {
                     return written_by_schema(oracle_types::garage{
                         {a_vehicle()}, {{3, "three"}}, {}, {}, "", oracle_types::sedan{{"maker"}, 4}, 2.5});
                 }},
    kind_of_read{"schema vehicle accessors", read_schema_accessors<oracle_types::vehicle, true>,
                 [] { return written_by_schema(a_vehicle()); }, true},
    kind_of_read{"schema vehicle accessors unverified", read_schema_accessors<oracle_types::vehicle, false>,
                 [] { return written_by_schema(a_vehicle()); }, true},
    kind_of_read{"schema numbers accessors", read_schema_accessors<oracle_types::numbers, true>,
                 [] { return written_by_schema(some_numbers); }, true},
    kind_of_read{"schema numbers accessors unverified", read_schema_accessors<oracle_types::numbers, false>,
                 [] { return written_by_schema(some_numbers); }, true},
    kind_of_read{"schema garage accessors", read_schema_accessors<oracle_types::garage, true>,
                 [] {
                     return written_by_schema(oracle_types::garage{
                         {a_vehicle(), a_vehicle()},
                         {{1, "one"}, {2, "two"}},
                         {{-1, {15, 1.0F, true}}},
                         {1, 2, 3},
                         "note",
                         oracle_types::truck{{"maker"}, {{19, 4.5F, false}}},
                         std::string("label")});
                 },
                 true},
    kind_of_read{"schema garage accessors unverified", read_schema_accessors<oracle_types::garage, false>,
                 [] {
                     return written_by_schema(oracle_types::garage{
                         {a_vehicle()}, {{3, "three"}}, {}, {}, "", oracle_types::sedan{{"maker"}, 4}, 2.5});
                 },
                 true},
};
}
