// Measures one public call of the library in each row, so that two commits of include/ are compared: the same
// file is built once against each include directory. One build holds the rows of the groups that its defines
// name: GROUP_SKIP (cbor::item_size), GROUP_DECODE (cbor::decode), GROUP_STRUCTS (cbor::structs<T>::decode),
// GROUP_SCHEMA (cbor::schema<T>::decode, cbor::schema<T>::view with a read of every member and with a read of one
// field, and cbor::schema<T>::at_path over the bytes), GROUP_LAZY (cbor::lazy::view, cbor::lazy::adopt, the reads of
// a lazy, and a walk that reads every element) and GROUP_PATH (cbor::at_path with a filter and with one field).
// GROUP_SCHEMA_FLATBUFFERS holds the rows of GROUP_SCHEMA that read, made with FlatBuffers over the FlatBuffers
// message of carsales; with FLATBUFFERS_VERIFIER each call runs the Verifier of FlatBuffers over the message first.
// ONLY_ROW_<row> leaves one row of GROUP_SCHEMA in the build. GROUP_MAKE builds the program that writes the
// carsales messages from bench/cars.json: the CBOR of cbor::encode and the Packed CBOR of cbor::schema; with
// MAKE_ONLY_PACKED it writes the Packed CBOR only, and with MAKE_FLATBUFFERS it writes the FlatBuffers message.
// A row is <call>/<message>/<hot|cold>. The hot row reads one copy of the message again and again. The cold row
// reads copies that lie one after the other in a buffer of two level three caches, each copy once. One sample is
// one timed pass over the messages of about PORTED_SAMPLE_BYTES bytes. A result that owns memory is kept until
// the timed pass has ended, so no result is freed in the timed pass.
// The environment gives the directory of the messages of bench/docs (PORTED_DOCS), the directory of the
// carsales messages (PORTED_MADE), the bytes of the level three cache (PORTED_LEVEL_THREE_BYTES), the samples of
// a row (PORTED_SAMPLES) and the mode (PORTED_MODE). The mode "check" runs each call once and prints the size of
// its message and a value that is computed from its result.
#include <benchmark/benchmark.h>
#include <cbor/cbor.hpp>

#if defined(GROUP_MAKE)
#include <nlohmann/json.hpp>
#endif

#if defined(GROUP_SCHEMA_FLATBUFFERS) || defined(MAKE_FLATBUFFERS)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnull-dereference"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#pragma GCC diagnostic ignored "-Warray-bounds"
#include <carsales_generated.h>
#include <flatbuffers/flatbuffers.h>
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <numeric>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <sys/resource.h>

#if defined(GROUP_MAKE) || defined(GROUP_STRUCTS) || defined(GROUP_SCHEMA)

struct Wheel {
    std::uint16_t diameter;
    float airPressure;
    bool snowTires;
};

template <>
struct cbor::describe_members<Wheel> {
    static constexpr std::optional<cbor::tag> tag = cbor::tag{1501};
    static constexpr std::tuple members{
        CBOR_MEMBER(Wheel, diameter),
        CBOR_MEMBER(Wheel, airPressure),
        CBOR_MEMBER(Wheel, snowTires),
    };
};

struct Engine {
    std::uint16_t horsepower;
    std::uint8_t cylinders;
    std::uint32_t cc;
    bool usesGas;
    bool usesElectric;
};

template <>
struct cbor::describe_members<Engine> {
    static constexpr std::optional<cbor::tag> tag = cbor::tag{1502};
    static constexpr std::tuple members{
        CBOR_MEMBER(Engine, horsepower),   CBOR_MEMBER(Engine, cylinders), CBOR_MEMBER(Engine, cc),
        CBOR_MEMBER(Engine, usesGas),      CBOR_MEMBER(Engine, usesElectric),
    };
};

struct Car {
    std::string_view make;
    std::string_view model;
    std::uint8_t color;
    std::uint8_t seats;
    std::uint8_t doors;
    std::vector<Wheel> wheels;
    std::uint16_t length;
    std::uint16_t width;
    std::uint16_t height;
    std::uint32_t weight;
    Engine engine;
    float fuelCapacity;
    float fuelLevel;
    bool hasPowerWindows;
    bool hasPowerSteering;
    bool hasCruiseControl;
    std::uint8_t cupHolders;
    bool hasNavSystem;
};

template <>
struct cbor::describe_members<Car> {
    static constexpr std::optional<cbor::tag> tag = cbor::tag{1500};
    static constexpr std::tuple members{
        CBOR_MEMBER(Car, make),
        CBOR_MEMBER(Car, model),
        CBOR_MEMBER(Car, color),
        CBOR_MEMBER(Car, seats),
        CBOR_MEMBER(Car, doors),
        CBOR_MEMBER(Car, wheels),
        CBOR_MEMBER(Car, length),
        CBOR_MEMBER(Car, width),
        CBOR_MEMBER(Car, height),
        CBOR_MEMBER(Car, weight),
        CBOR_MEMBER(Car, engine),
        CBOR_MEMBER(Car, fuelCapacity),
        CBOR_MEMBER(Car, fuelLevel),
        CBOR_MEMBER(Car, hasPowerWindows),
        CBOR_MEMBER(Car, hasPowerSteering),
        CBOR_MEMBER(Car, hasCruiseControl),
        CBOR_MEMBER(Car, cupHolders),
        CBOR_MEMBER(Car, hasNavSystem),
    };
};

struct ParkingLot {
    std::vector<Car> cars;
};

template <>
struct cbor::describe_members<ParkingLot> {
    static constexpr std::optional<cbor::tag> tag = cbor::tag{1503};
    static constexpr std::tuple members{
        CBOR_MEMBER(ParkingLot, cars),
    };
};

#endif

#if defined(GROUP_STRUCTS)

struct person {
    std::string name;
    std::int64_t age;
};

CBOR_DEFINE_TYPE_MEMBERS(person, cbor::tag{1900}, name, age);

#endif

namespace
{

using namespace std::string_view_literals;

[[maybe_unused]] constexpr std::size_t widest_argument_size = 8;

[[maybe_unused]] constexpr unsigned index_of_the_car_read = 500;

[[maybe_unused]] double sum_of_bytes(std::string_view const s)
{
    return double(std::transform_reduce(s.begin(), s.end(), std::uint64_t{0}, std::plus<>{},
                                        [](char const c) { return std::uint64_t(std::uint8_t(c)); }));
}

template <class V>
[[maybe_unused]] double number_of(V const &v)
{
    if (!v) [[unlikely]]
        std::abort();
    return double(*v);
}

template <class V>
[[maybe_unused]] double text_of(V const &v)
{
    if (!v) [[unlikely]]
        std::abort();
    return sum_of_bytes(*v);
}

#if defined(GROUP_MAKE) || defined(GROUP_STRUCTS) || defined(GROUP_SCHEMA)

double sum_of_lot(ParkingLot const &lot)
{
    double s = 0;
    for (auto const &c : lot.cars) {
        double w = 0;
        for (auto const &x : c.wheels)
            w += double(x.diameter) + double(x.airPressure) + double(x.snowTires);
        s += sum_of_bytes(c.make) + sum_of_bytes(c.model) + double(c.color) + double(c.seats) + double(c.doors) +
             w + double(c.length) + double(c.width) + double(c.height) + double(c.weight) +
             double(c.engine.horsepower) + double(c.engine.cylinders) + double(c.engine.cc) +
             double(c.engine.usesGas) + double(c.engine.usesElectric) + double(c.fuelCapacity) +
             double(c.fuelLevel) + double(c.hasPowerWindows) + double(c.hasPowerSteering) +
             double(c.hasCruiseControl) + double(c.cupHolders) + double(c.hasNavSystem);
    }
    return s;
}

#endif

[[maybe_unused]] std::string_view environment_value(char const *const name)
{
    char const *const value = std::getenv(name);
    return value == nullptr ? std::string_view{} : std::string_view(value);
}

template <class Number>
Number environment_number(char const *const name)
{
    std::string_view const text = environment_value(name);
    Number value = 0;
    if (std::from_chars(text.begin(), text.end(), value).ec != std::errc{}) {
        std::println(std::cerr, "ported: {} is \"{}\" and not a number", name, text);
        std::exit(EXIT_FAILURE);
    }
    return value;
}

std::string file_read(std::filesystem::path const &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::println(std::cerr, "ported: no file {}", path.string());
        std::exit(EXIT_FAILURE);
    }
    return {std::istreambuf_iterator<char>(in), {}};
}

#if defined(GROUP_MAKE)

[[maybe_unused]] constexpr std::size_t flatbuffers_alignment = 8;

int make_carsales(std::filesystem::path const &cars_json, std::filesystem::path const &directory)
{
    std::string const json_text = file_read(cars_json);
    nlohmann::json const json = nlohmann::json::parse(json_text);
    ParkingLot lot;
    for (auto const &c : json) {
        Car car{c["make"].get_ref<std::string const &>(),
                c["model"].get_ref<std::string const &>(),
                c["color"],
                c["seats"],
                c["doors"],
                {},
                c["length"],
                c["width"],
                c["height"],
                c["weight"],
                Engine{c["engine"]["horsepower"], c["engine"]["cylinders"], c["engine"]["cc"],
                       c["engine"]["usesGas"], c["engine"]["usesElectric"]},
                c["fuelCapacity"],
                c["fuelLevel"],
                c["hasPowerWindows"],
                c["hasPowerSteering"],
                c["hasCruiseControl"],
                c["cupHolders"],
                c["hasNavSystem"]};
        for (auto const &w : c["wheels"])
            car.wheels.push_back(Wheel{w["diameter"], w["airPressure"], w["snowTires"]});
        lot.cars.push_back(std::move(car));
    }
#if defined(MAKE_FLATBUFFERS)
    flatbuffers::FlatBufferBuilder builder;
    std::vector<flatbuffers::Offset<fbcar::Car>> cars;
    for (auto const &c : lot.cars) {
        std::vector<fbcar::Wheel> wheels;
        for (auto const &w : c.wheels)
            wheels.emplace_back(w.diameter, w.airPressure, w.snowTires);
        fbcar::Engine const engine(c.engine.horsepower, c.engine.cylinders, c.engine.cc, c.engine.usesGas,
                                   c.engine.usesElectric);
        cars.push_back(fbcar::CreateCar(builder, builder.CreateString(c.make.data(), c.make.size()),
                                        builder.CreateString(c.model.data(), c.model.size()), c.color, c.seats,
                                        c.doors, builder.CreateVectorOfStructs(wheels), c.length, c.width, c.height,
                                        c.weight, &engine, c.fuelCapacity, c.fuelLevel, c.hasPowerWindows,
                                        c.hasPowerSteering, c.hasCruiseControl, c.cupHolders, c.hasNavSystem));
    }
    builder.Finish(fbcar::CreateParkingLot(builder, builder.CreateVector(cars)));
    std::string message(builder.GetSize(), '\0');
    std::ranges::copy(builder.GetBufferSpan(), message.begin());
    message.resize(message.size() + (flatbuffers_alignment - message.size() % flatbuffers_alignment) % flatbuffers_alignment);
    std::ofstream(directory / "carsales_packed.flatbuffers", std::ios::binary) << message;
    std::println("made carsales_packed bytes={} value={:.17g}", message.size(), sum_of_lot(lot));
    std::println("made cc_of_car_500 value={:.17g}", double(lot.cars[index_of_the_car_read].engine.cc));
    return EXIT_SUCCESS;
#else
#if !defined(MAKE_ONLY_PACKED)
    auto const plain = cbor::encode<ParkingLot>(lot);
    if (!plain)
        return EXIT_FAILURE;
    std::ofstream(directory / "carsales.cbor", std::ios::binary) << *plain;
    std::println("made carsales bytes={} value={:.17g}", plain->size(), sum_of_lot(lot));
#endif
    auto const packed = cbor::schema<ParkingLot>::encode(lot);
    if (!packed)
        return EXIT_FAILURE;
    std::ofstream(directory / "carsales_packed.cbor", std::ios::binary) << *packed;
    std::println("made carsales_packed bytes={} value={:.17g}", packed->size(), sum_of_lot(lot));
    std::println("made cc_of_car_500 value={:.17g}", double(lot.cars[index_of_the_car_read].engine.cc));
    return EXIT_SUCCESS;
#endif
}

#else

constexpr int warm_up_calls = 5;
constexpr std::size_t default_sample_bytes = std::size_t{1} << 20;
[[maybe_unused]] constexpr std::size_t calls_of_a_short_read = std::size_t{1} << 14;
constexpr std::size_t buffer_per_level_three = 2;
constexpr std::size_t level_three_per_bytes_read = 2;

struct input {
    std::string name;
    std::string message;
};

struct encoded_bytes {
    std::shared_ptr<void const> owner;
    std::string_view message;
};

struct cold_copies {
    std::shared_ptr<std::string> buffer;
    std::shared_ptr<void const> owner;
    std::string holds;
    std::size_t taken;

    void fill(std::string const &row, input const &in, std::size_t const bytes)
    {
        buffer->assign(in.message);
        while (buffer->size() + buffer->size() <= bytes)
            buffer->append(std::string_view(*buffer));
        std::size_t const copies_left = (bytes - buffer->size()) / in.message.size();
        buffer->append(std::string_view(*buffer).substr(0, copies_left * in.message.size()));
        buffer->append(widest_argument_size, '\0');
        holds = row;
        taken = 0;
    }

    std::string_view take(std::size_t const bytes)
    {
        std::string_view const copies = std::string_view(*buffer).substr(taken, bytes);
        if (copies.size() != bytes) {
            std::println(std::cerr, "ported: the row {} reads more bytes than the cold buffer holds", holds);
            std::exit(EXIT_FAILURE);
        }
        taken += bytes;
        return copies;
    }
};

struct faults {
    long minor;
    long major;
};

faults faults_so_far()
{
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return {usage.ru_minflt, usage.ru_majflt};
}

template <class Result>
struct results_of_a_sample {
    std::vector<Result> kept;

    [[gnu::always_inline]] void keep(Result &&result)
    {
        if constexpr (std::is_trivially_destructible_v<Result>)
            benchmark::DoNotOptimize(result);
        else
            kept.push_back(std::move(result));
    }
};

template <class Operand, class Operation>
[[gnu::always_inline]] inline void call_on_each(std::vector<Operand> &operands, Operation const &operation,
                                                results_of_a_sample<std::invoke_result_t<Operation const &, Operand &>> &results)
{
    for (Operand &each : operands)
        results.keep(operation(each));
}

template <class Operand, class Operation>
auto results_for(std::vector<Operand> const &operands, Operation const &)
{
    results_of_a_sample<std::invoke_result_t<Operation const &, Operand &>> results;
    results.kept.reserve(operands.size());
    return results;
}

template <class Prepare>
auto operands_of_copies(std::shared_ptr<void const> const &owner, std::string_view const copies,
                        std::size_t const message_size, Prepare const &prepare)
{
    std::vector<std::invoke_result_t<Prepare const &, encoded_bytes>> operands;
    operands.reserve(copies.size() / message_size);
    for (std::string_view rest = copies; !rest.empty(); rest.remove_prefix(message_size))
        operands.push_back(prepare(encoded_bytes{owner, rest.substr(0, message_size)}));
    return operands;
}

template <class Prepare>
auto operands_of_one_copy(std::shared_ptr<void const> const &owner, std::string_view const message,
                          std::size_t const calls, Prepare const &prepare)
{
    std::vector<std::invoke_result_t<Prepare const &, encoded_bytes>> operands;
    operands.reserve(calls);
    for (std::size_t call = 0; call < calls; ++call)
        operands.push_back(prepare(encoded_bytes{owner, message}));
    return operands;
}

template <class Operand, class Operation>
void time_one_sample(benchmark::State &state, std::vector<Operand> &operands, std::size_t const message_size,
                     Operation const &operation)
{
    auto results = results_for(operands, operation);
    faults const before = faults_so_far();
    for (auto _ : state)
        call_on_each(operands, operation, results);
    faults const after = faults_so_far();
    state.counters["messages"] = static_cast<double>(operands.size());
    state.counters["message_bytes"] = static_cast<double>(message_size);
    state.counters["minor_faults"] = static_cast<double>(after.minor - before.minor);
    state.counters["major_faults"] = static_cast<double>(after.major - before.major);
}

template <class Operand, class Operation>
void warm_up_with(std::vector<Operand> &operands, Operation const &operation)
{
    auto results = results_for(operands, operation);
    call_on_each(operands, operation, results);
}

enum class rows_of_a_call { hot, hot_and_cold, hot_of_many_calls };

struct bench_setup {
    cold_copies cold;
    std::size_t buffer_bytes;
    std::size_t bytes_read_limit;
    std::size_t sample_bytes;
    int samples;
    std::vector<std::function<void()>> checks;
    std::vector<std::shared_ptr<input const>> inputs;
    std::vector<std::unique_ptr<bool>> hot_rows_warm;
};

template <class Prepare, class Operation, class Value>
void register_rows(bench_setup &setup, std::string const &call, input const &in, rows_of_a_call const rows,
                   Prepare const &prepare, Operation const &operation, Value const &value)
{
    std::size_t const size = in.message.size();
    std::size_t const calls = rows == rows_of_a_call::hot_of_many_calls
                                  ? calls_of_a_short_read
                                  : std::max<std::size_t>(1, setup.sample_bytes / size);
    std::size_t const batch_bytes = calls * size;
    std::string const name = call + "/" + in.name;
    auto const hot_owner = std::make_shared<std::string const>(in.message + std::string(widest_argument_size, '\0'));
    std::string_view const hot_message = std::string_view(*hot_owner).substr(0, size);
    setup.checks.push_back([name, hot_owner, hot_message, size, prepare, operation, value] {
        auto operand = prepare(encoded_bytes{hot_owner, hot_message});
        auto const result = operation(operand);
        std::println("check {} message_bytes={} value={:.17g}", name, size, value(result));
    });
    if (rows == rows_of_a_call::hot_and_cold) {
        if (static_cast<std::size_t>(setup.samples + warm_up_calls) * batch_bytes > setup.bytes_read_limit) {
            std::println(std::cerr, "ported: the cold row of {} reads more than {} bytes, and only these are cold",
                         name, setup.bytes_read_limit);
            std::exit(EXIT_FAILURE);
        }
        std::string const cold_row = name + "/cold";
        benchmark::RegisterBenchmark(
            cold_row,
            [&setup, &in, cold_row, size, batch_bytes, prepare, operation](benchmark::State &state) {
                cold_copies &cold = setup.cold;
                if (cold.holds != cold_row) {
                    cold.fill(cold_row, in, setup.buffer_bytes);
                    for (int call_number = 0; call_number < warm_up_calls; ++call_number) {
                        auto operands = operands_of_copies(cold.owner, cold.take(batch_bytes), size, prepare);
                        warm_up_with(operands, operation);
                    }
                }
                auto operands = operands_of_copies(cold.owner, cold.take(batch_bytes), size, prepare);
                time_one_sample(state, operands, size, operation);
            })
            ->Iterations(1)
            ->Repetitions(setup.samples)
            ->Unit(benchmark::kNanosecond);
    }
    bool &is_warm = *setup.hot_rows_warm.emplace_back(std::make_unique<bool>(false));
    benchmark::RegisterBenchmark(
        name + "/hot",
        [&is_warm, hot_owner, hot_message, size, calls, prepare, operation](benchmark::State &state) {
            if (!is_warm) {
                for (int call_number = 0; call_number < warm_up_calls; ++call_number) {
                    auto operands = operands_of_one_copy(hot_owner, hot_message, calls, prepare);
                    warm_up_with(operands, operation);
                }
                is_warm = true;
            }
            auto operands = operands_of_one_copy(hot_owner, hot_message, calls, prepare);
            time_one_sample(state, operands, size, operation);
        })
        ->Iterations(1)
        ->Repetitions(setup.samples)
        ->Unit(benchmark::kNanosecond);
}

std::shared_ptr<input const> input_of(bench_setup &setup, std::string const &name, std::string message)
{
    return setup.inputs.emplace_back(std::make_shared<input const>(name, std::move(message)));
}

std::shared_ptr<input const> input_of_file(bench_setup &setup, char const *const directory_variable, std::string const &name,
                                           std::string_view const extension = ".cbor")
{
    return input_of(setup, name,
                    file_read(std::filesystem::path(environment_value(directory_variable)) / (name + std::string(extension))));
}

encoded_bytes bytes_as_they_are(encoded_bytes const &encoded)
{
    return encoded;
}

[[maybe_unused]] constexpr std::array<std::string_view, 5> messages_of_floor{"records"sv, "tweet"sv, "ints"sv,
                                                                            "strings"sv, "deep"sv};

#if defined(GROUP_SKIP)

[[gnu::noinline]] std::size_t size_of_item(encoded_bytes &encoded)
{
    auto const size = cbor::item_size(encoded.message);
    if (!size) [[unlikely]]
        return 0;
    return *size;
}

void register_skip(bench_setup &setup)
{
    for (std::string_view const name : messages_of_floor)
        register_rows(setup, "item_size", *input_of_file(setup, "PORTED_DOCS", std::string(name)),
                      rows_of_a_call::hot_and_cold, bytes_as_they_are, size_of_item,
                      [](std::size_t const size) { return double(size); });
}

#endif

#if defined(GROUP_DECODE)

[[gnu::noinline]] auto tree_of_items(encoded_bytes &encoded)
{
    return cbor::decode(encoded.message);
}

void register_decode(bench_setup &setup)
{
    for (std::string_view const name : messages_of_floor)
        register_rows(setup, "decode", *input_of_file(setup, "PORTED_DOCS", std::string(name)),
                      rows_of_a_call::hot_and_cold, bytes_as_they_are, tree_of_items, [](auto const &tree) {
                          if (!tree) [[unlikely]]
                              std::abort();
                          std::string out;
                          if (!cbor::encode(out, **tree)) [[unlikely]]
                              std::abort();
                          return sum_of_bytes(out) + double(out.size());
                      });
}

#endif

#if defined(GROUP_STRUCTS)

constexpr std::string_view person_message = "\xd9\x07\x6c\xa3\x63"
                                            "age\x18\x1e\x64name\x63"
                                            "Ann\x61x\xd8\x1c\x82\x01\x02"sv;

[[gnu::noinline]] auto person_of(encoded_bytes &encoded)
{
    return cbor::structs<person>::decode(encoded.owner, encoded.message);
}

[[gnu::noinline]] auto lot_of_structs(encoded_bytes &encoded)
{
    return cbor::structs<ParkingLot>::decode(encoded.owner, encoded.message);
}

void register_structs(bench_setup &setup)
{
    register_rows(setup, "structs_decode", *input_of(setup, "person", std::string(person_message)),
                  rows_of_a_call::hot_and_cold, bytes_as_they_are, person_of, [](auto const &decoded) {
                      if (!decoded) [[unlikely]]
                          std::abort();
                      return sum_of_bytes((*decoded)->name) + double((*decoded)->age);
                  });
    register_rows(setup, "structs_decode", *input_of_file(setup, "PORTED_MADE", "carsales"),
                  rows_of_a_call::hot_and_cold, bytes_as_they_are, lot_of_structs, [](auto const &decoded) {
                      if (!decoded) [[unlikely]]
                          std::abort();
                      return sum_of_lot(**decoded);
                  });
}

#endif

#if defined(GROUP_SCHEMA)

#if !defined(ONLY_ROW_SCHEMA_DECODE) && !defined(ONLY_ROW_SCHEMA_VIEW_READ) && \
    !defined(ONLY_ROW_SCHEMA_VIEW_FIELD) && !defined(ONLY_ROW_SCHEMA_AT_PATH)
#define ONLY_ROW_SCHEMA_DECODE
#define ONLY_ROW_SCHEMA_VIEW_READ
#define ONLY_ROW_SCHEMA_VIEW_FIELD
#define ONLY_ROW_SCHEMA_AT_PATH
#endif

using lot_schema = cbor::schema<ParkingLot>;

// The call that opens a message is cbor::schema<T>::view; before commit dc97913d its name was path.
template <class Schema>
[[maybe_unused, gnu::always_inline]] inline auto view_of(encoded_bytes &encoded)
{
    if constexpr (requires { Schema::view(encoded.owner, encoded.message); })
        return Schema::view(encoded.owner, encoded.message);
    else
        return Schema::path(encoded.owner, encoded.message);
}

#if defined(ONLY_ROW_SCHEMA_DECODE)

[[gnu::noinline]] auto lot_of_schema(encoded_bytes &encoded)
{
    return lot_schema::decode(encoded.owner, encoded.message);
}

#endif

#if defined(ONLY_ROW_SCHEMA_VIEW_FIELD)

[[gnu::noinline]] double cc_of_car_500_of_the_view(encoded_bytes &encoded)
{
    auto const opened = view_of<lot_schema>(encoded);
    if (!opened) [[unlikely]]
        std::abort();
    return number_of(opened->template at_path<"$.cars[500].engine.cc">());
}

#endif

#if defined(ONLY_ROW_SCHEMA_AT_PATH)

[[gnu::noinline]] auto cc_of_car_500_of_the_bytes(encoded_bytes &encoded)
{
    return lot_schema::at_path<"$.cars[500].engine.cc">(encoded.message);
}

#endif

#if defined(ONLY_ROW_SCHEMA_VIEW_READ)

[[gnu::noinline]] double sum_of_every_member_of_the_view(encoded_bytes &encoded)
{
    auto const opened = view_of<lot_schema>(encoded);
    if (!opened) [[unlikely]]
        std::abort();
    auto const cars = opened->template at_path<"$.cars">();
    if (!cars) [[unlikely]]
        std::abort();
    double s = 0;
    for (std::size_t i = 0; i < cars->size(); ++i) {
        auto const car = cars->template at_path<"@[]">(i);
        if (!car) [[unlikely]]
            std::abort();
        auto const wheels = car->template at_path<"@.wheels">();
        if (!wheels) [[unlikely]]
            std::abort();
        double w = 0;
        for (std::size_t k = 0; k < wheels->size(); ++k) {
            auto const x = wheels->template at_path<"@[]">(k);
            if (!x) [[unlikely]]
                std::abort();
            w += number_of(x->template at_path<"@.diameter">()) + number_of(x->template at_path<"@.airPressure">()) +
                 number_of(x->template at_path<"@.snowTires">());
        }
        s += text_of(car->template at_path<"@.make">()) + text_of(car->template at_path<"@.model">()) +
             number_of(car->template at_path<"@.color">()) + number_of(car->template at_path<"@.seats">()) +
             number_of(car->template at_path<"@.doors">()) + w + number_of(car->template at_path<"@.length">()) +
             number_of(car->template at_path<"@.width">()) + number_of(car->template at_path<"@.height">()) +
             number_of(car->template at_path<"@.weight">()) +
             number_of(car->template at_path<"@.engine.horsepower">()) +
             number_of(car->template at_path<"@.engine.cylinders">()) +
             number_of(car->template at_path<"@.engine.cc">()) +
             number_of(car->template at_path<"@.engine.usesGas">()) +
             number_of(car->template at_path<"@.engine.usesElectric">()) +
             number_of(car->template at_path<"@.fuelCapacity">()) +
             number_of(car->template at_path<"@.fuelLevel">()) +
             number_of(car->template at_path<"@.hasPowerWindows">()) +
             number_of(car->template at_path<"@.hasPowerSteering">()) +
             number_of(car->template at_path<"@.hasCruiseControl">()) +
             number_of(car->template at_path<"@.cupHolders">()) +
             number_of(car->template at_path<"@.hasNavSystem">());
    }
    return s;
}

#endif

void register_schema(bench_setup &setup)
{
    input const &packed = *input_of_file(setup, "PORTED_MADE", "carsales_packed");
#if defined(ONLY_ROW_SCHEMA_DECODE)
    register_rows(setup, "schema_decode", packed, rows_of_a_call::hot_and_cold, bytes_as_they_are, lot_of_schema,
                  [](auto const &decoded) {
                      if (!decoded) [[unlikely]]
                          std::abort();
                      return sum_of_lot(**decoded);
                  });
#endif
#if defined(ONLY_ROW_SCHEMA_VIEW_READ)
    register_rows(setup, "schema_view_read", packed, rows_of_a_call::hot_and_cold, bytes_as_they_are,
                  sum_of_every_member_of_the_view, [](double const sum) { return sum; });
#endif
#if defined(ONLY_ROW_SCHEMA_VIEW_FIELD)
    register_rows(setup, "schema_view_field", packed, rows_of_a_call::hot_of_many_calls, bytes_as_they_are,
                  cc_of_car_500_of_the_view, [](double const cc) { return cc; });
#endif
#if defined(ONLY_ROW_SCHEMA_AT_PATH)
    register_rows(setup, "schema_at_path", packed, rows_of_a_call::hot_of_many_calls, bytes_as_they_are,
                  cc_of_car_500_of_the_bytes, [](auto const &cc) { return number_of(cc); });
#endif
}

#endif

#if defined(GROUP_SCHEMA_FLATBUFFERS)

// A call of the arm with the Verifier checks the whole message first, as a reader of FlatBuffers does with bytes
// that it does not trust. The arm without it reads the bytes with no check.
[[gnu::always_inline]] inline fbcar::ParkingLot const *lot_of_flatbuffers(encoded_bytes const &encoded)
{
#if defined(FLATBUFFERS_VERIFIER)
    flatbuffers::Verifier verifier(reinterpret_cast<std::uint8_t const *>(encoded.message.data()),
                                   encoded.message.size());
    if (!fbcar::VerifyParkingLotBuffer(verifier)) [[unlikely]]
        std::abort();
#endif
    return fbcar::GetParkingLot(encoded.message.data());
}

[[gnu::noinline]] double cc_of_car_500_of_the_view(encoded_bytes &encoded)
{
    return double(lot_of_flatbuffers(encoded)->cars()->Get(index_of_the_car_read)->engine()->cc());
}

// A call with the Verifier reads the whole message, so its sample holds as many calls as a sample of a row that
// reads the whole message.
#if defined(FLATBUFFERS_VERIFIER)
constexpr rows_of_a_call rows_of_one_field = rows_of_a_call::hot;
#else
constexpr rows_of_a_call rows_of_one_field = rows_of_a_call::hot_of_many_calls;
#endif

[[gnu::noinline]] double sum_of_every_member_of_the_view(encoded_bytes &encoded)
{
    double s = 0;
    for (fbcar::Car const *const car : *lot_of_flatbuffers(encoded)->cars()) {
        double w = 0;
        for (fbcar::Wheel const *const x : *car->wheels())
            w += double(x->diameter()) + double(x->air_pressure()) + double(x->snow_tires());
        fbcar::Engine const *const engine = car->engine();
        s += sum_of_bytes(car->make()->string_view()) + sum_of_bytes(car->model()->string_view()) +
             double(car->color()) + double(car->seats()) + double(car->doors()) + w + double(car->length()) +
             double(car->width()) + double(car->height()) + double(car->weight()) + double(engine->horsepower()) +
             double(engine->cylinders()) + double(engine->cc()) + double(engine->uses_gas()) +
             double(engine->uses_electric()) + double(car->fuel_capacity()) + double(car->fuel_level()) +
             double(car->has_power_windows()) + double(car->has_power_steering()) +
             double(car->has_cruise_control()) + double(car->cup_holders()) + double(car->has_nav_system());
    }
    return s;
}

void register_schema_of_flatbuffers(bench_setup &setup)
{
    input const &message = *input_of_file(setup, "PORTED_MADE", "carsales_packed", ".flatbuffers");
    register_rows(setup, "schema_view_read", message, rows_of_a_call::hot_and_cold, bytes_as_they_are,
                  sum_of_every_member_of_the_view, [](double const sum) { return sum; });
    register_rows(setup, "schema_view_field", message, rows_of_one_field, bytes_as_they_are,
                  cc_of_car_500_of_the_view, [](double const cc) { return cc; });
    register_rows(setup, "schema_at_path", message, rows_of_one_field, bytes_as_they_are,
                  cc_of_car_500_of_the_view, [](double const cc) { return cc; });
}

#endif

#if defined(GROUP_LAZY)

constexpr std::string_view small_map_message = "\xa2\x61\x61\x01\x61\x62\x82\x02\x03"sv;

double sum_of_lazy(cbor::lazy const &l)
{
    auto const t = l.type();
    if (!t) [[unlikely]]
        std::abort();
    switch (*t) {
    case cbor::type::text_string: {
        auto const v = l.get<std::string_view>();
        if (!v) [[unlikely]]
            std::abort();
        return sum_of_bytes(**v);
    }
    case cbor::type::unsigned_integer:
        return number_of(l.get<std::uint64_t>());
    case cbor::type::negative_integer:
        return number_of(l.get<std::int64_t>());
    case cbor::type::half_float:
    case cbor::type::single_float:
    case cbor::type::double_float:
        return number_of(l.get<double>());
    case cbor::type::false_value:
    case cbor::type::true_value:
        return number_of(l.get<bool>());
    case cbor::type::null:
        return 0;
    case cbor::type::array: {
        auto const e = l.elements();
        if (!e) [[unlikely]]
            std::abort();
        double s = 0;
        for (auto const x : *e) {
            if (!x) [[unlikely]]
                std::abort();
            s += sum_of_lazy(*x);
        }
        return s;
    }
    case cbor::type::tag:
    case cbor::type::map: {
        auto const e = l.entries();
        if (!e) [[unlikely]]
            std::abort();
        double s = 0;
        for (auto const x : *e) {
            if (!x) [[unlikely]]
                std::abort();
            s += sum_of_lazy(x->second);
        }
        return s;
    }
    default:
        std::abort();
    }
}

[[gnu::noinline]] auto lazy_of_view(encoded_bytes &encoded)
{
    return cbor::lazy::view(encoded.owner, encoded.message);
}

[[gnu::noinline]] auto lazy_of_adopted(std::string &encoded)
{
    return cbor::lazy::adopt(std::move(encoded));
}

[[gnu::noinline]] double sum_of_every_element_of_the_lazy(encoded_bytes &encoded)
{
    auto const root = cbor::lazy::view(encoded.owner, encoded.message);
    if (!root) [[unlikely]]
        std::abort();
    return sum_of_lazy(*root);
}

template <class Key, class Index>
std::int64_t value_at(cbor::lazy const &doc, Key const key, Index const index)
{
    auto const outer = doc.at(key);
    auto const inner = outer->at(index);
    auto const value = inner->template get<std::int64_t>();
    return value ? *value : -1;
}

template <class Key>
std::int64_t value_at(cbor::lazy const &doc, Key const key)
{
    auto const outer = doc.at(key);
    auto const value = outer->template get<std::int64_t>();
    return value ? *value : -1;
}

[[gnu::noinline]] std::int64_t sum_of_the_reads_of_the_lazy(cbor::lazy &doc)
{
    auto const size = doc.size();
    auto const type = doc.type();
    return value_at(doc, "a") + value_at(doc, "b", 1) + static_cast<std::int64_t>(*size) +
           static_cast<std::int64_t>(*type);
}

void register_lazy(bench_setup &setup)
{
    auto const sum_of_result = [](auto const &made) {
        if (!made) [[unlikely]]
            std::abort();
        return sum_of_lazy(*made);
    };
    auto const own_copy = [](encoded_bytes const &encoded) { return std::string(encoded.message); };
    input const &small = *input_of(setup, "small_map", std::string(small_map_message));
    input const &tweet = *input_of_file(setup, "PORTED_DOCS", "tweet");
    input const &carsales = *input_of_file(setup, "PORTED_MADE", "carsales");
    register_rows(setup, "lazy_view", small, rows_of_a_call::hot_and_cold, bytes_as_they_are, lazy_of_view,
                  sum_of_result);
    register_rows(setup, "lazy_view", tweet, rows_of_a_call::hot_and_cold, bytes_as_they_are, lazy_of_view,
                  sum_of_result);
    register_rows(setup, "lazy_adopt", small, rows_of_a_call::hot, own_copy, lazy_of_adopted, sum_of_result);
    register_rows(setup, "lazy_adopt", tweet, rows_of_a_call::hot, own_copy, lazy_of_adopted, sum_of_result);
    register_rows(
        setup, "lazy_read", small, rows_of_a_call::hot,
        [](encoded_bytes const &encoded) {
            auto const viewed = cbor::lazy::view(encoded.owner, encoded.message);
            if (!viewed) [[unlikely]]
                std::abort();
            return *viewed;
        },
        sum_of_the_reads_of_the_lazy, [](std::int64_t const sum) { return double(sum); });
    register_rows(setup, "lazy_view_walk", carsales, rows_of_a_call::hot_and_cold, bytes_as_they_are,
                  sum_of_every_element_of_the_lazy, [](double const sum) { return sum; });
}

#endif

#if defined(GROUP_PATH)

constexpr std::string_view four_floats_message =
    "\x84\xf9\x3e\x00\xfa\x3f\xc0\x00\x00\x01\xfb\x3f\xf1\x99\x99\x99\x99\x99\x9a"sv;

auto const &filter_query()
{
    static auto const query = cbor::path::compile<cbor::nodelist>("$[?@ == 1.5 || @ < 1.2]");
    if (!query) [[unlikely]]
        std::abort();
    return *query;
}

[[gnu::noinline]] auto nodes_of_the_filter(encoded_bytes &encoded)
{
    return cbor::at_path(encoded.owner, encoded.message, filter_query());
}

[[gnu::noinline]] auto cc_of_car_500(encoded_bytes &encoded)
{
    return cbor::at_path<"$.cars[500].engine.cc", std::uint32_t>(encoded.message);
}

void register_path(bench_setup &setup)
{
    register_rows(setup, "path_filter", *input_of(setup, "four_floats", std::string(four_floats_message)),
                  rows_of_a_call::hot_and_cold, bytes_as_they_are, nodes_of_the_filter, [](auto const &nodes) {
                      if (!nodes) [[unlikely]]
                          std::abort();
                      return double(nodes->size());
                  });
    register_rows(setup, "path_field", *input_of_file(setup, "PORTED_MADE", "carsales"),
                  rows_of_a_call::hot_and_cold, bytes_as_they_are, cc_of_car_500,
                  [](auto const &cc) { return number_of(cc); });
}

#endif

#endif

}

int main(int argc, char **argv)
{
#if defined(GROUP_MAKE)
    constexpr int arguments_of_make = 3;
    if (argc != arguments_of_make) {
        std::println(std::cerr, "usage: make <bench/cars.json> <directory of the carsales messages>");
        return EXIT_FAILURE;
    }
    std::vector<std::string> const arguments(argv, std::next(argv, argc));
    return make_carsales(arguments[1], arguments[2]);
#else
    std::size_t const level_three_bytes = environment_number<std::size_t>("PORTED_LEVEL_THREE_BYTES");
    bench_setup setup{};
    setup.buffer_bytes = buffer_per_level_three * level_three_bytes;
    setup.bytes_read_limit = level_three_bytes / level_three_per_bytes_read;
    setup.samples = environment_number<int>("PORTED_SAMPLES");
    setup.sample_bytes = environment_value("PORTED_SAMPLE_BYTES").empty()
                             ? default_sample_bytes
                             : environment_number<std::size_t>("PORTED_SAMPLE_BYTES");
    setup.cold.buffer = std::make_shared<std::string>();
    setup.cold.owner = setup.cold.buffer;
#if defined(GROUP_SKIP)
    register_skip(setup);
#endif
#if defined(GROUP_DECODE)
    register_decode(setup);
#endif
#if defined(GROUP_STRUCTS)
    register_structs(setup);
#endif
#if defined(GROUP_SCHEMA)
    register_schema(setup);
#endif
#if defined(GROUP_SCHEMA_FLATBUFFERS)
    register_schema_of_flatbuffers(setup);
#endif
#if defined(GROUP_LAZY)
    register_lazy(setup);
#endif
#if defined(GROUP_PATH)
    register_path(setup);
#endif
    if (environment_value("PORTED_MODE") == "check") {
        for (auto const &check : setup.checks)
            check();
        return EXIT_SUCCESS;
    }
    setup.cold.buffer->reserve(setup.buffer_bytes + widest_argument_size);
    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv))
        return EXIT_FAILURE;
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return EXIT_SUCCESS;
#endif
}
