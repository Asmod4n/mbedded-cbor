/**
 * @file
 * Holds every read of a byte of the library. A cursor goes over the bytes of the caller. It gives a block of
 * fixed size or a run of bytes after one comparison with the bytes left. A read that fails gives a failed
 * cursor, and the failed cursor holds the kind of the error. Reads the head of a data item. Keeps the count of
 * the items still to come under the bytes left.
 * https://www.rfc-editor.org/rfc/rfc8949#section-3
 */
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "error.hpp"

#if defined(__clang__)
#pragma clang unsafe_buffer_usage begin
#endif

namespace cbor
{

namespace detail
{

class budget;
class cursor;
struct head;
template <class T>
struct taken;

inline constexpr std::size_t count_of_errors = static_cast<std::size_t>(error::sharedref_not_cyclic);

inline constexpr std::array<std::byte, count_of_errors + 1> error_marks{};

template <std::size_t N>
inline constexpr std::array<std::byte, N> zero_bytes{};

inline constexpr unsigned bits_per_byte = std::numeric_limits<unsigned char>::digits;

template <std::size_t N>
class fixed
{
public:
    constexpr fixed() noexcept : first_byte{zero_bytes<N>.data()}
    {
    }

    template <std::size_t I>
    constexpr std::byte byte() const noexcept
    {
        static_assert(I < N, "The byte lies in the block.");
        return first_byte[I];
    }

    template <std::size_t O, std::size_t C>
    constexpr fixed<C> part() const noexcept
    {
        static_assert(O <= N && C <= N - O, "The part lies in the block.");
        return fixed<C>{first_byte + O};
    }

    template <std::unsigned_integral V>
    constexpr V big_endian() const noexcept
    {
        static_assert(sizeof(V) == N, "The value has the size of the block.");
        std::array<std::byte, N> wire{};
        std::copy_n(first_byte, N, wire.begin());
        V const value = std::bit_cast<V>(wire);
        return std::endian::native == std::endian::little ? std::byteswap(value) : value;
    }

private:
    constexpr explicit fixed(std::byte const *const first) noexcept : first_byte{first}
    {
    }

    std::byte const *first_byte;

    friend class cursor;

    template <std::size_t M>
    friend class fixed;
};

class bytes
{
public:
    constexpr bytes() noexcept = default;

    constexpr std::size_t size() const noexcept
    {
        return static_cast<std::size_t>(last - first);
    }

    std::string_view text() const noexcept
    {
        return {reinterpret_cast<char const *>(first), size()};
    }

private:
    constexpr bytes(std::byte const *const f, std::byte const *const l) noexcept : first{f}, last{l}
    {
    }

    std::byte const *first = zero_bytes<1>.data();
    std::byte const *last = zero_bytes<1>.data();

    friend class cursor;
};

template <class Read>
[[nodiscard]] constexpr auto read_with_new_budget(std::span<std::byte const> input, Read const &read) noexcept;

class budget
{
public:
    static constexpr std::size_t unlimited_work = std::numeric_limits<std::size_t>::max();
    static constexpr std::size_t work_factor = unlimited_work;

    [[nodiscard]] constexpr bool spend(std::uint64_t const bytes_read) noexcept
    {
        if (work_factor == unlimited_work)
            return true;
        if (bytes_read > work_left) [[unlikely]]
            return false;
        work_left -= bytes_read;
        return true;
    }

    [[nodiscard, gnu::cold]] constexpr cursor fail(error kind) noexcept;

    constexpr error kind_of_failure() const noexcept
    {
        return failure;
    }

private:
    explicit constexpr budget(std::size_t const bytes_of_input) noexcept : work_left{work_for(bytes_of_input)}
    {
    }

    static constexpr std::uint64_t work_for(std::uint64_t const bytes_of_input) noexcept
    {
        std::uint64_t const most = std::numeric_limits<std::uint64_t>::max();
        return bytes_of_input > most / work_factor ? most : bytes_of_input * work_factor;
    }

    std::uint64_t work_left;
    error failure{};

    template <class Read>
    friend constexpr auto read_with_new_budget(std::span<std::byte const> input, Read const &read) noexcept;

    template <class Read>
    friend constexpr auto read_a_padded_copy(std::span<std::byte const> input, Read const &read) noexcept;
};

class cursor
{
public:
    cursor(cursor const &) = delete;
    cursor &operator=(cursor const &) = delete;
    constexpr cursor(cursor &&) noexcept = default;
    constexpr cursor &operator=(cursor &&) noexcept = default;

    [[nodiscard]] static constexpr cursor over(std::span<std::byte const> const input, budget &work) noexcept
    {
        if (!work.spend(input.size())) [[unlikely]]
            return fail(error::too_little_data);
        if (input.data() == nullptr)
            return {zero_bytes<1>.data(), zero_bytes<1>.data()};
        return {input.data(), input.data() + input.size()};
    }

    [[nodiscard, gnu::cold]] static constexpr cursor fail(error const kind) noexcept
    {
        return {nullptr, error_marks.data() + static_cast<std::size_t>(kind)};
    }

    constexpr explicit operator bool() const noexcept
    {
        return at != nullptr;
    }

    constexpr error kind() const noexcept
    {
        return at != nullptr ? error{} : static_cast<error>(end - error_marks.data());
    }

    constexpr std::size_t left() const noexcept
    {
        return at != nullptr ? static_cast<std::size_t>(end - at) : 0;
    }

    template <std::size_t N>
    [[nodiscard]] constexpr bool peek(fixed<N> &out) const noexcept
    {
        if (left() < N) [[unlikely]]
            return false;
        out = fixed<N>{at};
        return true;
    }

    template <std::size_t N>
    [[nodiscard]] constexpr taken<fixed<N>> take() && noexcept;

    [[nodiscard]] constexpr taken<bytes> take(std::uint64_t n) && noexcept;

    [[nodiscard]] constexpr cursor skip(std::uint64_t const n) && noexcept
    {
        if (left() < n) [[unlikely]]
            return after_too_little_data();
        return {at + static_cast<std::size_t>(n), end};
    }

private:
    constexpr cursor(std::byte const *const a, std::byte const *const e) noexcept : at{a}, end{e}
    {
    }

    [[nodiscard, gnu::cold]] constexpr cursor after_too_little_data() const noexcept
    {
        return at != nullptr ? fail(error::too_little_data) : cursor{at, end};
    }

    template <std::size_t N>
    constexpr fixed<N> block_in_a_padded_copy() const noexcept
    {
        return fixed<N>{at};
    }

    friend class budget;

    template <class Read>
    friend constexpr auto read_a_padded_copy(std::span<std::byte const> input, Read const &read) noexcept;

    friend constexpr taken<head> read_head_in_a_padded_copy(cursor c) noexcept;

    std::byte const *at;
    std::byte const *end;
};

template <class T>
struct taken {
    cursor rest;
    T value;
};

template <std::size_t N>
constexpr taken<fixed<N>> cursor::take() && noexcept
{
    if (left() < N) [[unlikely]]
        return {after_too_little_data(), fixed<N>{}};
    return {cursor{at + N, end}, fixed<N>{at}};
}

constexpr taken<bytes> cursor::take(std::uint64_t const n) && noexcept
{
    if (left() < n) [[unlikely]]
        return {after_too_little_data(), bytes{}};
    return {cursor{at + static_cast<std::size_t>(n), end}, bytes{at, at + static_cast<std::size_t>(n)}};
}

constexpr cursor budget::fail(error const kind) noexcept
{
    failure = kind;
    return {nullptr, nullptr};
}

template <class Read>
constexpr auto read_with_new_budget(std::span<std::byte const> const input, Read const &read) noexcept
{
    static_assert(noexcept(read(std::declval<cursor>(), std::declval<budget &>())),
                  "A read of bytes throws nothing.");
    budget work{input.size()};
    return read(cursor::over(input, work), work);
}

class pending
{
public:
    [[nodiscard]] constexpr bool add(std::uint64_t const count, cursor const &c) noexcept
    {
        std::uint64_t const left = c.left();
        if (count > left || items > left - count) [[unlikely]]
            return false;
        items += count;
        return true;
    }

    [[nodiscard]] constexpr bool add_pairs(std::uint64_t const count, cursor const &c) noexcept
    {
        if (count > c.left() / items_per_pair) [[unlikely]]
            return false;
        return add(count * items_per_pair, c);
    }

    constexpr void one_done() noexcept
    {
        items -= items != 0;
    }

    constexpr bool none() const noexcept
    {
        return items == 0;
    }

private:
    static constexpr std::uint64_t items_per_pair = 2;

    std::uint64_t items = 0;
};

template <std::integral To>
[[nodiscard]] constexpr bool narrowed(std::uint64_t const from, To &out) noexcept
{
    if (!std::in_range<To>(from)) [[unlikely]]
        return false;
    out = static_cast<To>(from);
    return true;
}

struct head {
    static constexpr unsigned additional_information_bits = 5;
    static constexpr unsigned additional_information_mask = (1U << additional_information_bits) - 1;
    static constexpr unsigned one_byte_argument = 24;
    static constexpr unsigned two_byte_argument = 25;
    static constexpr unsigned four_byte_argument = 26;
    static constexpr unsigned eight_byte_argument = 27;
    static constexpr unsigned indefinite_length = 31;
    static constexpr unsigned major_byte_string = 2;
    static constexpr unsigned major_text_string = 3;
    static constexpr unsigned major_array = 4;
    static constexpr unsigned major_map = 5;
    static constexpr unsigned major_tag = 6;
    static constexpr unsigned major_simple = 7;
    static constexpr std::uint8_t simple_value_follows =
        (major_simple << additional_information_bits) | one_byte_argument;
    static constexpr std::uint64_t simple_value_one_byte_min = 32;
    static constexpr std::size_t initial_byte_size = 1;
    static constexpr std::size_t widest_size = initial_byte_size + sizeof(std::uint64_t);

    std::uint64_t argument;
    std::uint8_t initial;

    constexpr unsigned major() const noexcept
    {
        return static_cast<unsigned>(initial) >> additional_information_bits;
    }

    constexpr unsigned info() const noexcept
    {
        return initial & additional_information_mask;
    }

    constexpr bool is_reserved_simple_value() const noexcept
    {
        return initial == simple_value_follows && argument < simple_value_one_byte_min;
    }
};

[[nodiscard, gnu::cold]] constexpr taken<head> refuse_head(head const h) noexcept
{
    bool const is_indefinite_length = h.info() == head::indefinite_length &&
                                      h.major() >= head::major_byte_string && h.major() <= head::major_map;
    return {cursor::fail(is_indefinite_length ? error::indefinite_length : error::syntax_error), head{}};
}

template <std::unsigned_integral Argument>
[[nodiscard]] constexpr taken<head> read_argument_near_end(cursor c, std::uint8_t const initial) noexcept
{
    auto [rest, wire] = std::move(c).take<sizeof(Argument)>();
    if (!rest) [[unlikely]]
        return {std::move(rest), head{}};
    head const h{wire.template big_endian<Argument>(), initial};
    if (h.is_reserved_simple_value()) [[unlikely]]
        return refuse_head(h);
    return {std::move(rest), h};
}

[[nodiscard, gnu::cold, gnu::noinline]] constexpr taken<head> read_head_near_end(cursor c) noexcept
{
    auto [rest, first] = std::move(c).take<head::initial_byte_size>();
    if (!rest) [[unlikely]]
        return {std::move(rest), head{}};
    head const h{0, std::to_integer<std::uint8_t>(first.byte<0>())};
    unsigned const info = h.info();
    if (info < head::one_byte_argument)
        return {std::move(rest), head{info, h.initial}};
    if (info == head::one_byte_argument)
        return read_argument_near_end<std::uint8_t>(std::move(rest), h.initial);
    if (info == head::two_byte_argument)
        return read_argument_near_end<std::uint16_t>(std::move(rest), h.initial);
    if (info == head::four_byte_argument)
        return read_argument_near_end<std::uint32_t>(std::move(rest), h.initial);
    if (info == head::eight_byte_argument)
        return read_argument_near_end<std::uint64_t>(std::move(rest), h.initial);
    return refuse_head(h);
}

template <std::unsigned_integral Argument>
[[nodiscard, gnu::always_inline]] constexpr taken<head>
read_argument(cursor c, fixed<head::widest_size> const wide, std::uint8_t const initial) noexcept
{
    head const h{wide.part<head::initial_byte_size, sizeof(Argument)>().template big_endian<Argument>(), initial};
    if (h.is_reserved_simple_value()) [[unlikely]]
        return refuse_head(h);
    return {std::move(c).skip(head::initial_byte_size + sizeof(Argument)), h};
}

[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head(cursor c) noexcept
{
    fixed<head::widest_size> wide;
    if (!c.peek(wide)) [[unlikely]]
        return read_head_near_end(std::move(c));
    head const h{0, std::to_integer<std::uint8_t>(wide.byte<0>())};
    unsigned const info = h.info();
    if (info < head::one_byte_argument)
        return {std::move(c).skip(head::initial_byte_size), head{info, h.initial}};
    if (info < head::four_byte_argument) {
        if (info == head::one_byte_argument)
            return read_argument<std::uint8_t>(std::move(c), wide, h.initial);
        return read_argument<std::uint16_t>(std::move(c), wide, h.initial);
    }
    if (info == head::four_byte_argument)
        return read_argument<std::uint32_t>(std::move(c), wide, h.initial);
    if (info == head::eight_byte_argument) [[likely]]
        return read_argument<std::uint64_t>(std::move(c), wide, h.initial);
    return refuse_head(h);
}

[[nodiscard, gnu::cold, gnu::noinline]] constexpr cursor read_head_near_end_into(cursor c, head &out) noexcept
{
    auto [rest, h] = read_head_near_end(std::move(c));
    out = h;
    return std::move(rest);
}

template <std::unsigned_integral Argument>
[[nodiscard, gnu::always_inline]] constexpr cursor
read_argument_into(cursor c, fixed<head::widest_size> const wide, std::uint8_t const initial, head &out) noexcept
{
    out = head{wide.part<head::initial_byte_size, sizeof(Argument)>().template big_endian<Argument>(), initial};
    if (out.is_reserved_simple_value()) [[unlikely]] {
        out = head{};
        return cursor::fail(error::syntax_error);
    }
    return std::move(c).skip(head::initial_byte_size + sizeof(Argument));
}

[[nodiscard, gnu::always_inline]] constexpr cursor read_head_into(cursor c, head &out) noexcept
{
    fixed<head::widest_size> wide;
    if (!c.peek(wide)) [[unlikely]]
        return read_head_near_end_into(std::move(c), out);
    std::uint8_t const initial = std::to_integer<std::uint8_t>(wide.byte<0>());
    unsigned const info = initial & head::additional_information_mask;
    if (info < head::one_byte_argument) {
        out = head{info, initial};
        return std::move(c).skip(head::initial_byte_size);
    }
    if (info < head::four_byte_argument) {
        if (info == head::one_byte_argument)
            return read_argument_into<std::uint8_t>(std::move(c), wide, initial, out);
        return read_argument_into<std::uint16_t>(std::move(c), wide, initial, out);
    }
    if (info == head::four_byte_argument)
        return read_argument_into<std::uint32_t>(std::move(c), wide, initial, out);
    if (info == head::eight_byte_argument) [[likely]]
        return read_argument_into<std::uint64_t>(std::move(c), wide, initial, out);
    out = head{};
    return std::move(refuse_head(head{0, initial}).rest);
}

[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head_by_shift(cursor c) noexcept
{
    fixed<head::widest_size> wide;
    if (!c.peek(wide)) [[unlikely]]
        return read_head_near_end(std::move(c));
    std::uint8_t const initial = std::to_integer<std::uint8_t>(wide.byte<0>());
    unsigned const info = initial & head::additional_information_mask;
    if (info < head::one_byte_argument)
        return {std::move(c).skip(head::initial_byte_size), head{info, initial}};
    if (info > head::eight_byte_argument) [[unlikely]]
        return refuse_head(head{0, initial});
    std::size_t const argument_size = std::size_t{1} << (info - head::one_byte_argument);
    unsigned const unused_bits = bits_per_byte * static_cast<unsigned>(sizeof(std::uint64_t) - argument_size);
    head const h{wide.part<head::initial_byte_size, sizeof(std::uint64_t)>().big_endian<std::uint64_t>() >> unused_bits,
                 initial};
    if (h.is_reserved_simple_value()) [[unlikely]]
        return refuse_head(h);
    return {std::move(c).skip(head::initial_byte_size + argument_size), h};
}

struct width_of_a_head {
    std::uint8_t size;
    std::uint8_t unused_bits;
};

template <std::size_t Heads>
constexpr std::array<width_of_a_head, Heads> widths_of_heads() noexcept
{
    std::array<width_of_a_head, Heads> widths{};
    unsigned initial = 0;
    for (width_of_a_head &w : widths) {
        unsigned const info = initial & head::additional_information_mask;
        std::size_t const argument_size = info < head::one_byte_argument     ? 0
                                          : info <= head::eight_byte_argument ? std::size_t{1} << (info - head::one_byte_argument)
                                                                              : sizeof(std::uint64_t);
        w.size = info > head::eight_byte_argument ? std::uint8_t{0}
                                                  : static_cast<std::uint8_t>(head::initial_byte_size + argument_size);
        w.unused_bits = argument_size == 0
                            ? std::uint8_t{0}
                            : static_cast<std::uint8_t>(bits_per_byte * (sizeof(std::uint64_t) - argument_size));
        ++initial;
    }
    return widths;
}

inline constexpr auto widths_by_additional_information =
    widths_of_heads<std::size_t{1} << head::additional_information_bits>();

inline constexpr auto widths_by_initial_byte = widths_of_heads<std::size_t{1} << bits_per_byte>();

template <std::size_t Heads>
[[nodiscard, gnu::always_inline]] constexpr taken<head>
read_head_by(std::array<width_of_a_head, Heads> const &widths, std::size_t const index, cursor c,
             fixed<head::widest_size> const wide, std::uint8_t const initial) noexcept
{
    width_of_a_head const w = widths[index];
    if (w.size == 0) [[unlikely]]
        return refuse_head(head{0, initial});
    std::uint64_t const great =
        wide.part<head::initial_byte_size, sizeof(std::uint64_t)>().big_endian<std::uint64_t>() >> w.unused_bits;
    head const h{w.size == head::initial_byte_size ? initial & head::additional_information_mask : great, initial};
    if (h.is_reserved_simple_value()) [[unlikely]]
        return refuse_head(h);
    return {std::move(c).skip(w.size), h};
}

[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head_by_table(cursor c) noexcept
{
    fixed<head::widest_size> wide;
    if (!c.peek(wide)) [[unlikely]]
        return read_head_near_end(std::move(c));
    std::uint8_t const initial = std::to_integer<std::uint8_t>(wide.byte<0>());
    return read_head_by(widths_by_additional_information, initial & head::additional_information_mask, std::move(c),
                        wide, initial);
}

[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head_by_initial_byte(cursor c) noexcept
{
    fixed<head::widest_size> wide;
    if (!c.peek(wide)) [[unlikely]]
        return read_head_near_end(std::move(c));
    std::uint8_t const initial = std::to_integer<std::uint8_t>(wide.byte<0>());
    return read_head_by(widths_by_initial_byte, initial, std::move(c), wide, initial);
}

inline constexpr std::size_t longest_input_of_a_padded_copy = 16;

template <class Read>
constexpr auto read_a_padded_copy(std::span<std::byte const> const input, Read const &read) noexcept
{
    static_assert(noexcept(read(std::declval<cursor>(), std::declval<budget &>())),
                  "A read of bytes throws nothing.");
    std::array<std::byte, longest_input_of_a_padded_copy + sizeof(std::uint64_t)> copy{};
    std::size_t const size = std::min(input.size(), longest_input_of_a_padded_copy);
    std::copy_n(input.begin(), size, copy.begin());
    budget work{size};
    return read(cursor{copy.data(), copy.data() + size}, work);
}

[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head_in_a_padded_copy(cursor c) noexcept
{
    if (c.left() == 0) [[unlikely]]
        return read_head_near_end(std::move(c));
    fixed<head::widest_size> const wide = c.block_in_a_padded_copy<head::widest_size>();
    std::uint8_t const initial = std::to_integer<std::uint8_t>(wide.byte<0>());
    unsigned const info = initial & head::additional_information_mask;
    if (info < head::one_byte_argument)
        return {std::move(c).skip(head::initial_byte_size), head{info, initial}};
    if (info < head::four_byte_argument) {
        if (info == head::one_byte_argument)
            return read_argument<std::uint8_t>(std::move(c), wide, initial);
        return read_argument<std::uint16_t>(std::move(c), wide, initial);
    }
    if (info == head::four_byte_argument)
        return read_argument<std::uint32_t>(std::move(c), wide, initial);
    if (info == head::eight_byte_argument) [[likely]]
        return read_argument<std::uint64_t>(std::move(c), wide, initial);
    return refuse_head(head{0, initial});
}

[[nodiscard, gnu::cold, gnu::noinline]] constexpr cursor keep_the_kind_in_the_budget(cursor failed, budget &work) noexcept
{
    return work.fail(failed.kind());
}

[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head_with_the_kind_in_the_budget(cursor c, budget &work) noexcept
{
    auto [rest, h] = read_head(std::move(c));
    if (!rest) [[unlikely]]
        return {keep_the_kind_in_the_budget(std::move(rest), work), head{}};
    return {std::move(rest), h};
}

static_assert(sizeof(cursor) == 2 * sizeof(std::byte const *) && std::is_trivially_copyable_v<cursor> &&
                  !std::is_copy_constructible_v<cursor> && !std::is_copy_assignable_v<cursor> &&
                  std::is_nothrow_move_constructible_v<cursor> && std::is_nothrow_move_assignable_v<cursor>,
              "A cursor is two pointers. It moves and has no copy.");
static_assert(!std::is_constructible_v<fixed<head::widest_size>, std::span<std::byte const>> &&
                  !std::is_constructible_v<fixed<head::widest_size>, std::byte const *> &&
                  !std::is_constructible_v<bytes, std::byte const *, std::byte const *> &&
                  !std::is_constructible_v<bytes, std::span<std::byte const>> &&
                  !std::is_constructible_v<cursor, std::byte const *, std::byte const *> &&
                  !std::is_constructible_v<budget, std::size_t>,
              "Only the core makes a block, a run of bytes, a cursor and a budget.");
static_assert(noexcept(read_head(std::declval<cursor>())) && noexcept(read_head_near_end(std::declval<cursor>())) &&
                  noexcept(std::declval<cursor>().take(std::uint64_t{})) &&
                  noexcept(std::declval<cursor>().take<head::widest_size>()) &&
                  noexcept(std::declval<cursor>().skip(std::uint64_t{})) &&
                  noexcept(cursor::fail(error::too_little_data)),
              "No read of the core throws.");

class proof_of_the_core
{
    static constexpr std::size_t bytes_after_the_head = sizeof(std::uint64_t);
    static constexpr std::size_t widest_input = head::widest_size + bytes_after_the_head;
    static constexpr unsigned values_of_additional_information = 1U << head::additional_information_bits;
    static constexpr unsigned values_of_one_byte = 1U << bits_per_byte;
    static constexpr unsigned greatest_immediate_argument = 23;
    static constexpr unsigned first_reserved_information = 28;
    static constexpr std::uint8_t first_argument_byte_of_a_great_argument = 0x81;
    static constexpr std::uint8_t step_of_the_argument_bytes = 0x11;
    static constexpr std::uint8_t argument_byte_of_a_reserved_simple_value = 0x1f;
    static constexpr std::size_t nested_arrays = 100;
    static constexpr std::size_t size_of_an_array_head_with_one_byte = 2;
    static constexpr std::uint8_t initial_byte_of_an_array_with_one_byte = 0x98;
    static constexpr std::uint8_t initial_byte_of_an_unsigned_with_eight_bytes = 0x1b;
    static constexpr std::uint8_t initial_byte_of_an_unsigned_with_four_bytes = 0x1a;
    static constexpr std::size_t size_of_a_cut_head = 3;

public:
    struct read_by_rfc8949 {
        error kind;
        std::size_t size;
        std::uint64_t argument;
    };

    using input = std::array<std::byte, widest_input>;

    static constexpr read_by_rfc8949 read_as_rfc8949_says(input const &wire, std::size_t const length) noexcept
    {
        if (length == 0)
            return {error::too_little_data, 0, 0};
        unsigned const initial = std::to_integer<unsigned>(wire.front());
        unsigned const major = initial / values_of_additional_information;
        unsigned const information = initial % values_of_additional_information;
        if (information <= greatest_immediate_argument)
            return {error{}, head::initial_byte_size, information};
        if (information >= first_reserved_information) {
            bool const has_indefinite_length =
                information == head::indefinite_length && major >= head::major_byte_string && major <= head::major_map;
            return {has_indefinite_length ? error::indefinite_length : error::syntax_error, 0, 0};
        }
        std::size_t argument_size = 1;
        for (unsigned doubling = head::one_byte_argument; doubling < information; ++doubling)
            argument_size += argument_size;
        if (length < head::initial_byte_size + argument_size)
            return {error::too_little_data, 0, 0};
        std::uint64_t argument = 0;
        std::size_t index = 0;
        for (std::byte const b : wire) {
            if (index >= head::initial_byte_size && index < head::initial_byte_size + argument_size)
                argument = argument * values_of_one_byte + std::to_integer<std::uint64_t>(b);
            ++index;
        }
        if (major == head::major_simple && information == head::one_byte_argument &&
            argument < head::simple_value_one_byte_min)
            return {error::syntax_error, 0, 0};
        return {error{}, head::initial_byte_size + argument_size, argument};
    }

    static constexpr bool is_read_as_rfc8949_says(input const &wire, std::size_t const length) noexcept
    {
        read_by_rfc8949 const expected = read_as_rfc8949_says(wire, length);
        return read_with_new_budget(std::span<std::byte const>(wire).first(length),
                                    [&expected, &wire, length](cursor c, budget &) noexcept {
                                        auto [rest, h] = read_head(std::move(c));
                                        if (expected.kind != error{})
                                            return !rest && rest.kind() == expected.kind && rest.left() == 0 &&
                                                   h.argument == 0 && h.initial == 0;
                                        return static_cast<bool>(rest) && rest.kind() == error{} &&
                                               rest.left() == length - expected.size &&
                                               h.argument == expected.argument &&
                                               std::byte{h.initial} == wire.front();
                                    });
    }

    static constexpr input input_with(unsigned const initial, std::uint8_t const first_argument_byte,
                                      std::uint8_t const step) noexcept
    {
        input wire{};
        std::uint8_t next = first_argument_byte;
        bool is_initial = true;
        for (std::byte &b : wire) {
            b = is_initial ? static_cast<std::byte>(initial) : std::byte{next};
            next = is_initial ? next : static_cast<std::uint8_t>(next + step);
            is_initial = false;
        }
        return wire;
    }

    static constexpr bool every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(unsigned const major) noexcept
    {
        for (unsigned information = 0; information < values_of_additional_information; ++information) {
            unsigned const initial = major * values_of_additional_information + information;
            for (input const &wire :
                 {input_with(initial, first_argument_byte_of_a_great_argument, step_of_the_argument_bytes),
                  input_with(initial, argument_byte_of_a_reserved_simple_value, 0)})
                for (std::size_t length = 0; length <= widest_input; ++length)
                    if (!is_read_as_rfc8949_says(wire, length))
                        return false;
        }
        return true;
    }

    static constexpr std::array<std::byte, head::widest_size> unsigned_with_eight_bytes(std::uint64_t const value) noexcept
    {
        std::array<std::byte, head::widest_size> wire{};
        unsigned shift = std::numeric_limits<std::uint64_t>::digits;
        bool is_initial = true;
        for (std::byte &b : wire) {
            shift -= is_initial ? 0 : bits_per_byte;
            b = is_initial ? std::byte{initial_byte_of_an_unsigned_with_eight_bytes}
                           : static_cast<std::byte>((value >> shift) % values_of_one_byte);
            is_initial = false;
        }
        return wire;
    }

    static constexpr bool a_great_argument_is_read_and_is_refused_as_a_length_and_as_a_count() noexcept
    {
        for (std::uint64_t const value :
             {std::uint64_t{1} << std::numeric_limits<std::uint32_t>::digits,
              std::uint64_t{1} << (std::numeric_limits<std::uint64_t>::digits - 1),
              std::numeric_limits<std::uint64_t>::max()}) {
            auto const wire = unsigned_with_eight_bytes(value);
            bool const good = read_with_new_budget(wire, [value](cursor c, budget &) noexcept {
                auto [rest, h] = read_head(std::move(c));
                if (!rest || h.argument != value || rest.left() != 0)
                    return false;
                pending open;
                if (open.add(value, rest) || open.add_pairs(value, rest) || !open.none())
                    return false;
                std::size_t narrow = 0;
                if (narrowed(value, narrow) != (value <= std::numeric_limits<std::size_t>::max()))
                    return false;
                std::uint8_t narrowest = 0;
                if (narrowed(value, narrowest) || narrowest != 0)
                    return false;
                auto [after, run] = std::move(rest).take(value);
                if (after || after.kind() != error::too_little_data || run.size() != 0)
                    return false;
                cursor const skipped = std::move(after).skip(value);
                return !skipped && skipped.kind() == error::too_little_data;
            });
            if (!good)
                return false;
        }
        return true;
    }

    static constexpr bool the_counts_of_nested_arrays_are_summed() noexcept
    {
        std::array<std::byte, nested_arrays * size_of_an_array_head_with_one_byte> wire{};
        std::size_t count = nested_arrays;
        bool is_initial = true;
        for (std::byte &b : wire) {
            b = is_initial ? std::byte{initial_byte_of_an_array_with_one_byte} : static_cast<std::byte>(count);
            count -= is_initial ? 0 : 1;
            is_initial = !is_initial;
        }
        return read_with_new_budget(wire, [size = wire.size()](cursor c, budget &) noexcept {
            pending open;
            std::uint64_t claimed = 0;
            for (;;) {
                auto [rest, h] = read_head(std::move(c));
                if (!rest)
                    return false;
                if (!open.add(h.argument, rest))
                    return claimed <= size && claimed + h.argument > rest.left();
                claimed += h.argument;
                c = std::move(rest);
            }
        });
    }

    static constexpr bool a_failed_cursor_stays_failed_with_its_first_kind() noexcept
    {
        std::array<std::byte, size_of_a_cut_head> const wire{std::byte{initial_byte_of_an_unsigned_with_four_bytes}};
        return read_with_new_budget(wire, [](cursor c, budget &) noexcept {
            auto [failed, h] = read_head(std::move(c));
            if (failed || failed.kind() != error::too_little_data || h.argument != 0 || h.initial != 0)
                return false;
            cursor skipped = std::move(failed).skip(0);
            if (skipped || skipped.kind() != error::too_little_data || skipped.left() != 0)
                return false;
            auto [after_run, run] = std::move(skipped).take(0);
            if (after_run || after_run.kind() != error::too_little_data || run.size() != 0)
                return false;
            auto [after_block, block] = std::move(after_run).take<head::initial_byte_size>();
            if (after_block || after_block.kind() != error::too_little_data ||
                block.byte<0>() != std::byte{})
                return false;
            fixed<head::widest_size> wide;
            if (after_block.peek(wide) || wide.byte<0>() != std::byte{})
                return false;
            pending open;
            if (open.add(1, after_block) || !open.add(0, after_block))
                return false;
            auto [again, second] = read_head(std::move(after_block));
            cursor const syntax = cursor::fail(error::syntax_error);
            return !again && again.kind() == error::too_little_data && second.argument == 0 &&
                   syntax.kind() == error::syntax_error &&
                   cursor::fail(error::sharedref_not_cyclic).kind() == error::sharedref_not_cyclic;
        });
    }

    static constexpr bool the_zero_bytes_have_an_address() noexcept
    {
        std::byte const *const first = zero_bytes<1>.data();
        return first != nullptr;
    }

    static constexpr bool an_empty_input_gives_a_good_cursor_with_no_byte() noexcept
    {
        return read_with_new_budget(std::span<std::byte const>{}, [](cursor c, budget &) noexcept {
            if (!c || c.left() != 0 || c.kind() != error{})
                return false;
            auto [rest, run] = std::move(c).take(0);
            if (!rest || run.size() != 0)
                return false;
            auto [failed, h] = read_head(std::move(rest));
            return !failed && failed.kind() == error::too_little_data && h.argument == 0;
        });
    }

};

static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(0));
static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(1));
static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(head::major_byte_string));
static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(head::major_text_string));
static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(head::major_array));
static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(head::major_map));
static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(head::major_tag));
static_assert(proof_of_the_core::every_head_of_a_major_type_at_every_length_is_read_as_rfc8949_says(head::major_simple));
static_assert(proof_of_the_core::a_great_argument_is_read_and_is_refused_as_a_length_and_as_a_count());
static_assert(proof_of_the_core::the_counts_of_nested_arrays_are_summed());
static_assert(proof_of_the_core::a_failed_cursor_stays_failed_with_its_first_kind());
static_assert(!__builtin_constant_p(proof_of_the_core::the_zero_bytes_have_an_address()) ||
              proof_of_the_core::an_empty_input_gives_a_good_cursor_with_no_byte());

}

}

#if defined(__clang__)
#pragma clang unsafe_buffer_usage end
#endif
