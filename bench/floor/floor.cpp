// Measures two kinds of work on a CBOR message: "heads" reads every head of the message, "skip" gives the
// size of the item that the message is. One build holds one arm: the library (cbor::item_size), a reader
// written here with no check (hand), the same reader with the bound checks of a safe reader (hand_checked),
// the reader with no check that loads eight bytes for an argument of each size (hand_wide), or TinyCBOR. The
// environment gives the directory of the messages (FLOOR_DOCS), the bytes of the level three cache
// (FLOOR_LEVEL_THREE_BYTES), the samples of a row (FLOOR_SAMPLES) and the mode (FLOOR_MODE). The mode "check"
// prints the count and the CRC32C of the heads that the arm read, and the result of a cut message. The mode
// "count:<input>" runs one call of each kind of work on that message, for a count of instructions.
// An arm of ARM_FORM is the loop of cbor::item_size, written here over the read core of the library, with one
// open form of the core that FORM names. The forms are no part of the library: run.sh adds them with
// forms.patch to a copy of include/ in the directory of the run, and only an arm of ARM_FORM builds with that
// copy. The forms are: how a head comes back, how the size of an argument is chosen, how a
// short input is read, where the kind of an error lies, and whether the reads are inlined.
// FLOOR_HUGE_PAGES=1 asks the kernel for huge pages under the cold buffer. FLOOR_SAMPLE_BYTES sets the bytes
// that one sample reads. The cold buffer is written by copies that double it; FLOOR_FILL=message_by_message
// writes it one message after the other, as the runs before 2026-12-01 did.
// https://www.rfc-editor.org/rfc/rfc8949#section-3
#if !defined(COUNT_ONLY)
#include <benchmark/benchmark.h>
#endif

#if defined(ARM_LIBRARY)
#include <cbor/item_size.hpp>
#elif defined(ARM_FORM)
#include <cbor/core.hpp>
#elif defined(ARM_TINYCBOR)
#include <tinycbor/cbor.h>
#elif !defined(ARM_HAND) && !defined(ARM_HAND_CHECKED) && !defined(ARM_HAND_WIDE)
#error "one of ARM_LIBRARY, ARM_FORM, ARM_HAND, ARM_HAND_CHECKED, ARM_HAND_WIDE, ARM_TINYCBOR names the arm"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cerrno>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <memory>
#include <utility>

#include <nmmintrin.h>
#include <sys/mman.h>
#include <sys/resource.h>

namespace
{

constexpr std::size_t widest_argument_size = 8;

enum major_type : unsigned {
    major_unsigned_integer,
    major_negative_integer,
    major_byte_string,
    major_text_string,
    major_array,
    major_map,
    major_tag,
    major_simple_or_float
};

enum additional_information_of_argument : unsigned {
    two_byte_argument = 25,
    four_byte_argument,
    eight_byte_argument
};

enum simple_value : std::uint64_t {
    simple_value_false = 20,
    simple_value_true,
    simple_value_null,
    simple_value_undefined
};

struct sum_of_heads {
    std::uint64_t count;
    std::uint64_t sum;

    [[gnu::always_inline]] void add(unsigned const major, std::uint64_t const argument)
    {
        ++count;
        sum += major + argument;
    }
};

struct crc32c_of_heads {
    std::uint64_t count;
    std::uint64_t crc;

    void add(unsigned const major, std::uint64_t const argument)
    {
        ++count;
        crc = _mm_crc32_u8(static_cast<std::uint32_t>(crc), static_cast<std::uint8_t>(major));
        crc = _mm_crc32_u64(crc, argument);
    }
};

struct no_heads {
    [[gnu::always_inline]] void add(unsigned, std::uint64_t)
    {
    }
};

template <class Heads>
struct item_read {
    Heads heads;
    std::size_t size;
};

#if defined(ARM_HAND) || defined(ARM_HAND_CHECKED) || defined(ARM_HAND_WIDE)

#if defined(ARM_HAND_CHECKED)
constexpr bool checked = true;
#else
constexpr bool checked = false;
#endif

constexpr unsigned additional_information_bits = 5;
constexpr unsigned additional_information_mask = (1U << additional_information_bits) - 1;
constexpr unsigned one_byte_argument = 24;
constexpr std::size_t initial_byte_size = 1;

struct head {
    unsigned major;
    std::uint64_t argument;
    std::size_t size;
};

template <class Argument>
[[gnu::always_inline]] inline Argument read_big_endian(std::string_view const encoded)
{
    std::array<char, sizeof(Argument)> big;
    std::copy_n(encoded.begin(), sizeof(Argument), big.begin());
    return std::byteswap(std::bit_cast<Argument>(big));
}

#if defined(ARM_HAND_WIDE)

constexpr unsigned bits_per_byte = 8;

[[gnu::always_inline]] inline head read_head(std::string_view const encoded)
{
    unsigned const initial_byte = static_cast<unsigned char>(encoded.front());
    unsigned const major = initial_byte >> additional_information_bits;
    unsigned const additional_information = initial_byte & additional_information_mask;
    if (additional_information < one_byte_argument)
        return {major, additional_information, initial_byte_size};
    std::size_t const argument_size = std::size_t{1} << (additional_information - one_byte_argument);
    std::string_view after_initial_byte = encoded;
    after_initial_byte.remove_prefix(initial_byte_size);
    unsigned const unused_bits = bits_per_byte * static_cast<unsigned>(widest_argument_size - argument_size);
    return {major, read_big_endian<std::uint64_t>(after_initial_byte) >> unused_bits,
            initial_byte_size + argument_size};
}

#else

template <class Argument>
[[gnu::always_inline]] inline head read_head_with(unsigned const major,
                                                  std::string_view const after_initial_byte)
{
    if (checked && after_initial_byte.size() < sizeof(Argument)) [[unlikely]]
        return {};
    return {major, read_big_endian<Argument>(after_initial_byte), initial_byte_size + sizeof(Argument)};
}

[[gnu::always_inline]] inline head read_head(std::string_view const encoded)
{
    if (checked && encoded.empty()) [[unlikely]]
        return {};
    unsigned const initial_byte = static_cast<unsigned char>(encoded.front());
    unsigned const major = initial_byte >> additional_information_bits;
    unsigned const additional_information = initial_byte & additional_information_mask;
    if (additional_information < one_byte_argument)
        return {major, additional_information, initial_byte_size};
    std::string_view after_initial_byte = encoded;
    after_initial_byte.remove_prefix(initial_byte_size);
    if (additional_information < four_byte_argument) {
        if (additional_information == one_byte_argument)
            return read_head_with<std::uint8_t>(major, after_initial_byte);
        return read_head_with<std::uint16_t>(major, after_initial_byte);
    }
    if (additional_information == four_byte_argument)
        return read_head_with<std::uint32_t>(major, after_initial_byte);
    if (checked && additional_information != eight_byte_argument) [[unlikely]]
        return {};
    return read_head_with<std::uint64_t>(major, after_initial_byte);
}

#endif

constexpr unsigned data_items_per_pair_exponent = 1;

template <class Heads>
[[gnu::always_inline]] inline item_read<Heads> read_item(std::string_view const encoded)
{
    Heads heads{};
    std::string_view rest = encoded;
    std::uint64_t pending = 1;
    do {
        --pending;
        head const h = read_head(rest);
        if (checked && h.size == 0) [[unlikely]]
            return {};
        heads.add(h.major, h.argument);
        rest.remove_prefix(h.size);
        if (h.major == major_byte_string || h.major == major_text_string) {
            if (checked && h.argument > rest.size()) [[unlikely]]
                return {};
            rest.remove_prefix(h.argument);
        } else if (h.major == major_array || h.major == major_map) {
            unsigned const doubling = h.major == major_map ? data_items_per_pair_exponent : 0;
            if (checked && (h.argument > rest.size() >> doubling ||
                            pending + (h.argument << doubling) > rest.size())) [[unlikely]]
                return {};
            pending += h.argument << doubling;
        } else if (h.major == major_tag) {
            ++pending;
        }
    } while (pending != 0);
    return {heads, encoded.size() - rest.size()};
}

constexpr bool gives_heads = true;

#elif defined(ARM_TINYCBOR)

template <class Heads>
struct heads_walked {
    Heads heads;
    CborValue after;
    bool well_formed;
};

template <class Heads>
heads_walked<Heads> walk_items(CborValue const &first, Heads const &before)
{
    Heads heads = before;
    CborValue it = first;
    while (!cbor_value_at_end(&it)) {
        switch (cbor_value_get_type(&it)) {
        case CborIntegerType: {
            std::uint64_t raw;
            if (cbor_value_get_raw_integer(&it, &raw) != CborNoError) [[unlikely]]
                return {};
            heads.add(cbor_value_is_negative_integer(&it) ? major_negative_integer : major_unsigned_integer,
                      raw);
            break;
        }
        case CborByteStringType:
        case CborTextStringType: {
            std::size_t length;
            if (cbor_value_get_string_length(&it, &length) != CborNoError) [[unlikely]]
                return {};
            heads.add(cbor_value_is_byte_string(&it) ? major_byte_string : major_text_string, length);
            if (cbor_value_advance(&it) != CborNoError) [[unlikely]]
                return {};
            continue;
        }
        case CborArrayType:
        case CborMapType: {
            bool const is_map = cbor_value_is_map(&it);
            std::size_t length;
            if ((is_map ? cbor_value_get_map_length(&it, &length)
                        : cbor_value_get_array_length(&it, &length)) != CborNoError) [[unlikely]]
                return {};
            heads.add(is_map ? major_map : major_array, length);
            CborValue inside;
            if (cbor_value_enter_container(&it, &inside) != CborNoError) [[unlikely]]
                return {};
            heads_walked<Heads> const walked = walk_items(inside, heads);
            if (!walked.well_formed) [[unlikely]]
                return {};
            heads = walked.heads;
            if (cbor_value_leave_container(&it, &walked.after) != CborNoError) [[unlikely]]
                return {};
            continue;
        }
        case CborTagType: {
            CborTag number;
            if (cbor_value_get_tag(&it, &number) != CborNoError) [[unlikely]]
                return {};
            heads.add(major_tag, number);
            break;
        }
        case CborSimpleType: {
            std::uint8_t value;
            if (cbor_value_get_simple_type(&it, &value) != CborNoError) [[unlikely]]
                return {};
            heads.add(major_simple_or_float, value);
            break;
        }
        case CborBooleanType: {
            bool value;
            if (cbor_value_get_boolean(&it, &value) != CborNoError) [[unlikely]]
                return {};
            heads.add(major_simple_or_float, value ? simple_value_true : simple_value_false);
            break;
        }
        case CborNullType:
            heads.add(major_simple_or_float, simple_value_null);
            break;
        case CborUndefinedType:
            heads.add(major_simple_or_float, simple_value_undefined);
            break;
        case CborHalfFloatType: {
            std::uint16_t bits;
            if (cbor_value_get_half_float(&it, &bits) != CborNoError) [[unlikely]]
                return {};
            heads.add(major_simple_or_float, bits);
            break;
        }
        case CborFloatType: {
            float value;
            if (cbor_value_get_float(&it, &value) != CborNoError) [[unlikely]]
                return {};
            heads.add(major_simple_or_float, std::bit_cast<std::uint32_t>(value));
            break;
        }
        case CborDoubleType: {
            double value;
            if (cbor_value_get_double(&it, &value) != CborNoError) [[unlikely]]
                return {};
            heads.add(major_simple_or_float, std::bit_cast<std::uint64_t>(value));
            break;
        }
        default:
            return {};
        }
        if (cbor_value_advance_fixed(&it) != CborNoError) [[unlikely]]
            return {};
    }
    return {heads, it, true};
}

template <class Heads>
item_read<Heads> read_item(std::string_view const encoded)
{
    std::uint8_t const *const first = reinterpret_cast<std::uint8_t const *>(encoded.data());
    CborParser parser;
    CborValue item;
    if (cbor_parser_init(first, encoded.size(), 0, &parser, &item) != CborNoError) [[unlikely]]
        return {};
    heads_walked<Heads> const walked = walk_items(item, Heads{});
    if (!walked.well_formed) [[unlikely]]
        return {};
    return {walked.heads,
            static_cast<std::size_t>(std::distance(first, cbor_value_get_next_byte(&walked.after)))};
}

template <>
item_read<no_heads> read_item<no_heads>(std::string_view const encoded)
{
    std::uint8_t const *const first = reinterpret_cast<std::uint8_t const *>(encoded.data());
    CborParser parser;
    CborValue item;
    if (cbor_parser_init(first, encoded.size(), 0, &parser, &item) != CborNoError) [[unlikely]]
        return {};
    do {
        if (cbor_value_advance(&item) != CborNoError) [[unlikely]]
            return {};
    } while (!cbor_value_at_end(&item));
    return {{}, static_cast<std::size_t>(std::distance(first, cbor_value_get_next_byte(&item)))};
}

constexpr bool checked = true;
constexpr bool gives_heads = true;

#elif defined(ARM_FORM)

using cbor::detail::budget;
using cbor::detail::cursor;
using cbor::detail::head;
using cbor::detail::pending;
using cbor::detail::taken;

[[gnu::noinline]] taken<head> read_head_not_inlined(cursor c) noexcept
{
    return cbor::detail::read_head(std::move(c));
}

[[gnu::noinline]] taken<cbor::detail::bytes> take_not_inlined(cursor c, std::uint64_t const size) noexcept
{
    return std::move(c).take(size);
}

[[gnu::noinline]] cursor read_head_not_inlined_into(cursor c, head &out) noexcept
{
    return cbor::detail::read_head_into(std::move(c), out);
}

[[gnu::noinline]] cursor skip_not_inlined(cursor c, std::uint64_t const size) noexcept
{
    return std::move(c).skip(size);
}

struct form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        auto [rest, h] = cbor::detail::read_head(std::move(c));
        out = h;
        return std::move(rest);
    }

    [[gnu::always_inline]] static cursor skip(cursor c, std::uint64_t const size, budget &) noexcept
    {
        return std::move(c).skip(size);
    }

    [[gnu::always_inline]] static cursor fail(budget &) noexcept
    {
        return cursor::fail(cbor::error::too_little_data);
    }
};

struct form_out : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        return cbor::detail::read_head_into(std::move(c), out);
    }
};

struct form_shift : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        auto [rest, h] = cbor::detail::read_head_by_shift(std::move(c));
        out = h;
        return std::move(rest);
    }
};

struct form_table : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        auto [rest, h] = cbor::detail::read_head_by_table(std::move(c));
        out = h;
        return std::move(rest);
    }
};

struct form_initial : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        auto [rest, h] = cbor::detail::read_head_by_initial_byte(std::move(c));
        out = h;
        return std::move(rest);
    }
};

struct form_in_a_padded_copy : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        auto [rest, h] = cbor::detail::read_head_in_a_padded_copy(std::move(c));
        out = h;
        return std::move(rest);
    }
};

struct form_padded : form_value {
};

struct form_budget : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &work) noexcept
    {
        auto [rest, h] = cbor::detail::read_head_with_the_kind_in_the_budget(std::move(c), work);
        out = h;
        return std::move(rest);
    }

    [[gnu::always_inline]] static cursor skip(cursor c, std::uint64_t const size, budget &work) noexcept
    {
        cursor rest = std::move(c).skip(size);
        if (!rest) [[unlikely]]
            return cbor::detail::keep_the_kind_in_the_budget(std::move(rest), work);
        return rest;
    }

    [[gnu::always_inline]] static cursor fail(budget &work) noexcept
    {
        return work.fail(cbor::error::too_little_data);
    }
};

struct form_noinline : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        auto [rest, h] = read_head_not_inlined(std::move(c));
        out = h;
        return std::move(rest);
    }

    [[gnu::always_inline]] static cursor skip(cursor c, std::uint64_t const size, budget &) noexcept
    {
        return std::move(take_not_inlined(std::move(c), size).rest);
    }
};

struct form_noinline_out : form_value {
    [[gnu::always_inline]] static cursor next(cursor c, head &out, budget &) noexcept
    {
        return read_head_not_inlined_into(std::move(c), out);
    }

    [[gnu::always_inline]] static cursor skip(cursor c, std::uint64_t const size, budget &) noexcept
    {
        return skip_not_inlined(std::move(c), size);
    }
};

template <class Heads, class Form>
[[gnu::always_inline]] inline item_read<Heads> read_item_in(cursor c, budget &work, std::size_t const size) noexcept
{
    Heads heads{};
    pending open;
    for (;;) {
        head h{};
        cursor rest = Form::next(std::move(c), h, work);
        if (!rest) [[unlikely]]
            return {};
        unsigned const major = h.major();
        heads.add(major, h.argument);
        if (major == major_byte_string || major == major_text_string) {
            c = Form::skip(std::move(rest), h.argument, work);
            if (!c) [[unlikely]]
                return {};
        } else if (major == major_array || major == major_map) {
            bool const fits = major == major_map ? open.add_pairs(h.argument, rest) : open.add(h.argument, rest);
            if (!fits) [[unlikely]] {
                c = Form::fail(work);
                return {};
            }
            c = std::move(rest);
        } else if (major == major_tag) {
            if (!open.add(1, rest)) [[unlikely]] {
                c = Form::fail(work);
                return {};
            }
            c = std::move(rest);
        } else {
            c = std::move(rest);
        }
        if (open.none())
            return {heads, size - c.left()};
        open.one_done();
    }
}

template <class Heads>
[[gnu::always_inline]] inline item_read<Heads> read_item(std::string_view const encoded)
{
    std::span<std::byte const> const input = std::as_bytes(std::span(encoded));
    if constexpr (std::same_as<FORM, form_padded>) {
        if (encoded.size() <= cbor::detail::longest_input_of_a_padded_copy)
            return cbor::detail::read_a_padded_copy(input, [size = encoded.size()](cursor c, budget &work) noexcept {
                return read_item_in<Heads, form_in_a_padded_copy>(std::move(c), work, size);
            });
    }
    return cbor::detail::read_with_new_budget(input, [size = encoded.size()](cursor c, budget &work) noexcept {
        return read_item_in<Heads, FORM>(std::move(c), work, size);
    });
}

constexpr bool checked = true;
constexpr bool gives_heads = true;

#else

template <class Heads>
item_read<Heads> read_item(std::string_view const encoded)
{
    auto const size = cbor::item_size(encoded);
    if (!size) [[unlikely]]
        return {};
    return {{}, *size};
}

constexpr bool checked = true;
constexpr bool gives_heads = false;

#endif

[[gnu::noinline]] item_read<sum_of_heads> read_every_head(std::string_view const message)
{
    return read_item<sum_of_heads>(message);
}

[[gnu::noinline]] std::size_t skip_every_item(std::string_view const message)
{
    return read_item<no_heads>(message).size;
}

struct input {
    std::string name;
    std::string message;
};

std::vector<input> read_inputs(std::filesystem::path const &directory)
{
    std::vector<std::filesystem::path> files;
    for (auto const &entry : std::filesystem::directory_iterator(directory))
        if (entry.path().extension() == ".cbor")
            files.push_back(entry.path());
    std::ranges::sort(files);
    std::vector<input> inputs;
    for (auto const &file : files) {
        std::ifstream stream(file, std::ios::binary);
        inputs.push_back({file.stem().string(), std::string(std::istreambuf_iterator<char>(stream),
                                                            std::istreambuf_iterator<char>())});
    }
    return inputs;
}

std::string padded(std::string_view const message)
{
    std::string copy(message);
    copy.append(widest_argument_size, '\0');
    return copy;
}

bool check_is_passed(std::vector<input> const &inputs)
{
    bool passed = true;
    for (auto const &in : inputs) {
        std::string const whole = padded(in.message);
        std::string_view const message = std::string_view(whole).substr(0, in.message.size());
        item_read<crc32c_of_heads> const heads = read_item<crc32c_of_heads>(message);
        item_read<sum_of_heads> const timed = read_every_head(message);
        std::size_t const size = skip_every_item(message);
        bool const good = heads.size == message.size() && timed.size == message.size() &&
                          size == message.size() && timed.heads.count == heads.heads.count;
        passed = passed && good;
        std::print("check {} {} good={} size={} ", ARM_NAME, in.name, good ? "read" : "FAILED", size);
        if (gives_heads)
            std::print("count={} crc32c={:08x} ", heads.heads.count, heads.heads.crc);
        else
            std::print("count=none crc32c=none ");
        if (!checked) {
            std::println("cut=not-run");
            continue;
        }
        bool every_cut_is_refused = true;
        for (std::size_t const kept : {message.size() - 1, message.size() / 2, std::size_t{0}}) {
            std::string const cut_whole = padded(message.substr(0, kept));
            std::string_view const cut = std::string_view(cut_whole).substr(0, kept);
            every_cut_is_refused = every_cut_is_refused && read_every_head(cut).size == 0 &&
                                   skip_every_item(cut) == 0 && read_item<crc32c_of_heads>(cut).size == 0;
        }
        passed = passed && every_cut_is_refused;
        std::println("cut={}", every_cut_is_refused ? "refused" : "ACCEPTED");
    }
    return passed;
}

int count_one_call(std::vector<input> const &inputs, std::string_view const name)
{
    for (auto const &in : inputs) {
        if (in.name != name)
            continue;
        std::string const whole = padded(in.message);
        std::string_view const message = std::string_view(whole).substr(0, in.message.size());
        item_read<sum_of_heads> const heads = read_every_head(message);
        std::size_t const size = skip_every_item(message);
        std::println("count {} {} size={} heads={} sum={}", ARM_NAME, in.name, size, heads.heads.count,
                     heads.heads.sum);
        return size == message.size() && heads.size == message.size() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    std::println(std::cerr, "floor: no input has the name {}", name);
    return EXIT_FAILURE;
}

#if !defined(COUNT_ONLY)

constexpr int warm_up_calls = 5;
constexpr std::size_t default_sample_bytes = std::size_t{1} << 20;
constexpr std::size_t huge_page_bytes = std::size_t{1} << 21;
constexpr std::size_t bytes_per_kibibyte = 1024;
std::size_t sample_bytes = default_sample_bytes;

void ask_for_huge_pages(std::string &buffer)
{
    void *first = buffer.data();
    std::size_t space = buffer.capacity();
    if (std::align(huge_page_bytes, huge_page_bytes, first, space) == nullptr)
        return;
    if (madvise(first, space - space % huge_page_bytes, MADV_HUGEPAGE) != 0)
        std::println(std::cerr, "floor: the kernel gave no huge pages: {}", std::generic_category().message(errno));
}

double huge_kibibytes_of_the_process()
{
    std::ifstream status("/proc/self/smaps_rollup");
    for (std::string line; std::getline(status, line);)
        if (line.starts_with("AnonHugePages:")) {
            std::string_view const number = std::string_view(line).substr(line.find_first_of("0123456789"));
            double kibibytes = 0;
            std::from_chars(number.begin(), number.end(), kibibytes);
            return kibibytes;
        }
    return 0;
}
constexpr std::size_t buffer_per_level_three = 2;
constexpr std::size_t level_three_per_bytes_read = 2;

struct cold_copies {
    std::string buffer;
    std::string_view holds;
    std::size_t taken;
    bool is_filled_message_by_message;

    void fill(input const &in, std::size_t const bytes)
    {
        buffer.assign(in.message);
        while (is_filled_message_by_message && buffer.size() + in.message.size() <= bytes)
            buffer.append(in.message);
        while (buffer.size() + buffer.size() <= bytes)
            buffer.append(std::string_view(buffer));
        std::size_t const copies_left = (bytes - buffer.size()) / in.message.size();
        buffer.append(std::string_view(buffer).substr(0, copies_left * in.message.size()));
        buffer.append(widest_argument_size, '\0');
        holds = in.name;
        taken = 0;
    }

    std::span<char const> take(std::size_t const bytes)
    {
        std::span<char const> const copies = std::span<char const>(buffer).subspan(taken, bytes);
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

template <class Operation>
[[gnu::always_inline]] inline void call_on_each(std::span<char const> const copies,
                                                std::size_t const message_size, Operation const &operation)
{
    for (std::span<char const> rest = copies; !rest.empty(); rest = rest.subspan(message_size)) {
        auto result = operation(std::string_view(rest.first(message_size)));
        benchmark::DoNotOptimize(result);
    }
}

template <class Operation>
void time_one_sample(benchmark::State &state, std::span<char const> const copies,
                     std::size_t const message_size, Operation const &operation)
{
    faults const before = faults_so_far();
    for (auto _ : state)
        call_on_each(copies, message_size, operation);
    faults const after = faults_so_far();
    state.counters["messages"] = static_cast<double>(copies.size() / message_size);
    state.counters["message_bytes"] = static_cast<double>(message_size);
    state.counters["minor_faults"] = static_cast<double>(after.minor - before.minor);
    state.counters["major_faults"] = static_cast<double>(after.major - before.major);
    state.counters["huge_mebibytes"] = huge_kibibytes_of_the_process() / bytes_per_kibibyte;
}

std::size_t messages_per_sample(input const &in)
{
    return std::max<std::size_t>(1, sample_bytes / in.message.size());
}

struct hot_copy {
    std::string message;
    bool is_warm;
};

template <class Operation>
void register_rows(std::string const &kind, input const &in, cold_copies &cold, hot_copy &hot,
                   std::size_t const buffer_bytes, int const samples, Operation const &operation)
{
    std::size_t const size = in.message.size();
    std::size_t const batch_bytes = messages_per_sample(in) * size;
    std::string const cold_row = kind + "/" + in.name + "/cold";
    benchmark::RegisterBenchmark(
        cold_row,
        [&in, &cold, size, batch_bytes, buffer_bytes, operation](benchmark::State &state) {
            if (cold.holds != in.name) {
                cold.fill(in, buffer_bytes);
                for (int call = 0; call < warm_up_calls; ++call)
                    call_on_each(cold.take(batch_bytes), size, operation);
            }
            time_one_sample(state, cold.take(batch_bytes), size, operation);
        })
        ->Iterations(1)
        ->Repetitions(samples)
        ->Unit(benchmark::kNanosecond);
    benchmark::RegisterBenchmark(
        kind + "/" + in.name + "/hot",
        [&hot, size, batch_bytes, operation](benchmark::State &state) {
            std::span<char const> const one = std::span<char const>(hot.message).first(size);
            std::size_t const calls = batch_bytes / size;
            if (!hot.is_warm) {
                for (int call = 0; call < warm_up_calls; ++call)
                    for (std::size_t i = 0; i < calls; ++i)
                        call_on_each(one, size, operation);
                hot.is_warm = true;
            }
            faults const before = faults_so_far();
            for (auto _ : state)
                for (std::size_t i = 0; i < calls; ++i)
                    call_on_each(one, size, operation);
            faults const after = faults_so_far();
            state.counters["messages"] = static_cast<double>(calls);
            state.counters["message_bytes"] = static_cast<double>(size);
            state.counters["minor_faults"] = static_cast<double>(after.minor - before.minor);
            state.counters["major_faults"] = static_cast<double>(after.major - before.major);
        })
        ->Iterations(1)
        ->Repetitions(samples)
        ->Unit(benchmark::kNanosecond);
}

#endif

std::string_view environment_value(char const *const name)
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
        std::println(std::cerr, "floor: {} is \"{}\" and not a number", name, text);
        std::exit(EXIT_FAILURE);
    }
    return value;
}

}

int main([[maybe_unused]] int argc, [[maybe_unused]] char **argv)
{
    constexpr std::string_view count_mode = "count:";
    std::string_view const directory = environment_value("FLOOR_DOCS");
    std::string_view const mode = environment_value("FLOOR_MODE");
    std::vector<input> const inputs = read_inputs(directory);
    if (inputs.empty()) {
        std::println(std::cerr, "floor: no .cbor file in FLOOR_DOCS, which is \"{}\"", directory);
        return EXIT_FAILURE;
    }
    if (mode == "check")
        return check_is_passed(inputs) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (mode.starts_with(count_mode))
        return count_one_call(inputs, mode.substr(count_mode.size()));
#if defined(COUNT_ONLY)
    return EXIT_FAILURE;
#else
    std::size_t const level_three_bytes = environment_number<std::size_t>("FLOOR_LEVEL_THREE_BYTES");
    int const samples = environment_number<int>("FLOOR_SAMPLES");
    std::size_t const buffer_bytes = buffer_per_level_three * level_three_bytes;
    std::size_t const bytes_read_limit = level_three_bytes / level_three_per_bytes_read;
    if (!environment_value("FLOOR_SAMPLE_BYTES").empty())
        sample_bytes = environment_number<std::size_t>("FLOOR_SAMPLE_BYTES");
    cold_copies cold{};
    cold.buffer.reserve(buffer_bytes + widest_argument_size);
    cold.is_filled_message_by_message = environment_value("FLOOR_FILL") == "message_by_message";
    if (environment_value("FLOOR_HUGE_PAGES") == "1")
        ask_for_huge_pages(cold.buffer);
    std::vector<hot_copy> hot;
    for (auto const &in : inputs) {
        std::size_t const bytes_read =
            static_cast<std::size_t>(samples + warm_up_calls) * messages_per_sample(in) * in.message.size();
        if (bytes_read > bytes_read_limit) {
            std::println(std::cerr,
                         "floor: the cold row of {} reads {} bytes, and only the first {} bytes are cold",
                         in.name, bytes_read, bytes_read_limit);
            return EXIT_FAILURE;
        }
        hot.push_back({padded(in.message), false});
    }
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        register_rows("heads", inputs[i], cold, hot[i], buffer_bytes, samples,
                      [](std::string_view const message) { return read_every_head(message); });
        register_rows("skip", inputs[i], cold, hot[i], buffer_bytes, samples,
                      [](std::string_view const message) { return skip_every_item(message); });
    }
    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv))
        return EXIT_FAILURE;
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return EXIT_SUCCESS;
#endif
}
