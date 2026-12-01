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

    template <class Read>
    friend constexpr auto read_with_new_budget(std::span<std::byte const> input, Read const &read) noexcept;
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

struct head {
    static constexpr unsigned additional_information_bits = 5;
    static constexpr unsigned additional_information_mask = (1U << additional_information_bits) - 1;
    static constexpr unsigned one_byte_argument = 24;
    static constexpr unsigned two_byte_argument = 25;
    static constexpr unsigned four_byte_argument = 26;
    static constexpr unsigned eight_byte_argument = 27;
    static constexpr unsigned indefinite_length = 31;
    static constexpr unsigned major_byte_string = 2;
    static constexpr unsigned major_map = 5;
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

}

}

#if defined(__clang__)
#pragma clang unsafe_buffer_usage end
#endif
