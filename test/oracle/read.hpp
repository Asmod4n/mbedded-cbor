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
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdfloat>
#include <string>
#include <string_view>
#include <tuple>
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

// Reads a tree that a decode gave into the two forms of its value.
template <class Tree>
oracle::tree_reading read_tree(Tree const &tree)
{
    if (!tree)
        return {static_cast<int>(tree.error()), 0, 0, {}, {}, false};
    oracle::tree_reading read{};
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
    return read;
}

oracle::tree_reading read_decode(std::string_view const encoded)
{
    try {
        return read_tree(cbor::decode(encoded));
    } catch (std::exception const &) {
        return {0, 0, 0, {}, {}, true};
    }
}

oracle::tree_reading read_decode_cycles(std::string_view const encoded)
{
    try {
        return read_tree(cbor::decode_cycles(encoded));
    } catch (std::exception const &) {
        return {0, 0, 0, {}, {}, true};
    }
}

oracle::tree_reading read_parse_edn(std::string_view const text)
{
    try {
        return read_tree(cbor::parse_edn(text));
    } catch (std::exception const &) {
        return {0, 0, 0, {}, {}, true};
    }
}

// A value that a decode gave is compared by the bytes that the encoder of the same library writes for it. The
// write path of both libraries is the same code, so equal bytes say equal values. An error of the encoder is
// shown as a negative number, so that it does not meet an error of the decoder.
template <class Written>
oracle::value_reading value_as_bytes(Written const &written)
{
    if (!written)
        return {-static_cast<int>(written.error()), {}, false};
    return {0, *written, false};
}

template <class T>
oracle::value_reading read_structs(std::string_view const encoded)
{
    try {
        auto const value = cbor::structs<T>::decode(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false};
        return value_as_bytes(cbor::encode<T>(**value));
    } catch (std::exception const &) {
        return {0, {}, true};
    }
}

template <class T>
oracle::value_reading read_structs_cycles(std::string_view const encoded)
{
    try {
        auto const value = cbor::structs<T>::decode_cycles(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false};
        return value_as_bytes(cbor::encode_cycles<T>(**value));
    } catch (std::exception const &) {
        return {0, {}, true};
    }
}

template <class T>
oracle::value_reading read_schema(std::string_view const encoded)
{
    try {
        auto const value = cbor::schema<T>::decode(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false};
        return value_as_bytes(cbor::schema<T>::encode(**value));
    } catch (std::exception const &) {
        return {0, {}, true};
    }
}

template <class T>
oracle::value_reading read_schema_unverified(std::string_view const encoded)
{
    try {
        auto const value = cbor::schema<T>::unverified_decode(std::string(encoded));
        if (!value)
            return {static_cast<int>(value.error()), {}, false};
        return value_as_bytes(cbor::schema<T>::encode(**value));
    } catch (std::exception const &) {
        return {0, {}, true};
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
};

}
