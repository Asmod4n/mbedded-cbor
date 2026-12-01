/**
 * @file
 * Holds every read of a byte of the library. A cursor goes over the bytes of the caller. It gives a block of
 * fixed size or a run of bytes after one comparison with the bytes left. A read that fails gives a failed
 * cursor, and the failed cursor holds the kind of the error. Reads the head of a data item. Keeps the count of
 * the items still to come under the bytes left. Reads from a copy of the input at constant evaluation, where a
 * char is not read as a byte. The copy has one byte more than the input, so that it is never empty.
 * Holds every write of a byte of the library too. A sink goes over a window of an output. It writes a head or
 * a run of bytes after one comparison with the room left. A write that fails gives a failed sink. Only the
 * functions that make a window make a sink.
 * https://www.rfc-editor.org/rfc/rfc8949#section-3
 */
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if __has_include(<sys/uio.h>)
#include <sys/uio.h>
#endif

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

template <bool Wide>
class sink;

inline constexpr std::size_t count_of_errors = static_cast<std::size_t>(error::sharedref_not_cyclic);

inline constexpr std::array<std::byte, count_of_errors + 1> error_marks{};

template <std::size_t N>
inline constexpr std::array<std::byte, N> zero_bytes{};

inline constexpr unsigned bits_per_byte = std::numeric_limits<unsigned char>::digits;

constexpr std::size_t saturating_add(std::size_t const a, std::size_t const b) noexcept
{
    std::size_t const most = std::numeric_limits<std::size_t>::max();
    return b > most - a ? most : a + b;
}

template <class T>
[[nodiscard]] constexpr T &pointee(T *const pointer) noexcept
{
    return *pointer;
}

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

    template <class V>
        requires std::is_arithmetic_v<V> || std::same_as<V, std::byte>
    constexpr V little_endian() const noexcept
    {
        static_assert(sizeof(V) == N, "The value has the size of the block.");
        std::array<std::byte, N> wire{};
        std::copy_n(first_byte, N, wire.begin());
        if (std::endian::native != std::endian::little)
            std::ranges::reverse(wire);
        return std::bit_cast<V>(wire);
    }

    constexpr bool operator==(std::span<char const, N> const constant) const noexcept
    {
        std::array<std::byte, N> read{};
        std::copy_n(first_byte, N, read.begin());
        std::array<std::byte, N> expected{};
        std::ranges::transform(constant, expected.begin(), [](char const c) { return static_cast<std::byte>(c); });
        return read == expected;
    }

    [[nodiscard]] constexpr cursor again(budget &work) const noexcept;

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

    constexpr std::span<std::byte const> span() const noexcept
    {
        return {first, size()};
    }

    [[nodiscard]] constexpr bool big_endian(std::uint64_t &out) const noexcept
    {
        std::byte const *const significant =
            std::find_if(first, last, [](std::byte const b) { return b != std::byte{}; });
        if (static_cast<std::size_t>(last - significant) > sizeof(std::uint64_t)) [[unlikely]]
            return false;
        out = 0;
        std::for_each(significant, last, [&out](std::byte const b) {
            out = out << bits_per_byte | std::to_integer<std::uint64_t>(b);
        });
        return true;
    }

    template <class Predicate>
    constexpr std::size_t count_if(Predicate const &holds) const noexcept
    {
        return static_cast<std::size_t>(std::count_if(first, last, holds));
    }

    friend constexpr bool operator==(bytes const a, bytes const b) noexcept
    {
        return std::equal(a.first, a.last, b.first, b.last);
    }

    friend constexpr std::strong_ordering operator<=>(bytes const a, bytes const b) noexcept
    {
        return std::lexicographical_compare_three_way(a.first, a.last, b.first, b.last);
    }

#if __has_include(<sys/uio.h>)
    iovec piece() const noexcept
    {
        iovec v{};
        v.iov_base = const_cast<std::byte *>(first);
        v.iov_len = size();
        return v;
    }
#endif

private:
    constexpr bytes(std::byte const *const f, std::byte const *const l) noexcept : first{f}, last{l}
    {
    }

    std::byte const *first = zero_bytes<1>.data();
    std::byte const *last = zero_bytes<1>.data();

    friend class cursor;

    template <bool Wide>
    friend class sink;
};

template <class Read>
[[nodiscard, gnu::always_inline]] constexpr auto read_with_new_budget(std::string_view input, Read const &read) noexcept(
    noexcept(read(std::declval<cursor>(), std::declval<budget &>())));

class budget
{
public:
    static constexpr std::size_t unlimited_work = std::numeric_limits<std::size_t>::max();
    static constexpr std::size_t work_factor = unlimited_work;
    static constexpr std::uint32_t nesting_depth = 1024;

    [[nodiscard]] constexpr bool spend(std::uint64_t const bytes_read) noexcept
    {
        if (work_factor == unlimited_work)
            return true;
        if (bytes_read > work_left) [[unlikely]]
            return false;
        work_left -= bytes_read;
        return true;
    }

    [[nodiscard]] constexpr bool descend() noexcept
    {
        if (depth_left == 0) [[unlikely]]
            return false;
        --depth_left;
        return true;
    }

    constexpr void ascend() noexcept
    {
        ++depth_left;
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
    std::uint32_t depth_left = nesting_depth;

    template <class Read>
    friend constexpr auto read_with_new_budget(std::string_view input, Read const &read) noexcept(
        noexcept(read(std::declval<cursor>(), std::declval<budget &>())));
};

template <class T>
struct taken;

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

    [[nodiscard]] static cursor over(std::string_view const input, budget &work) noexcept
    {
        return over(std::as_bytes(std::span(input)), work);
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
            return after_too_little_data(at, end);
        return {at + static_cast<std::size_t>(n), end};
    }

    [[nodiscard]] constexpr taken<cursor> enter(std::uint64_t n) && noexcept;

    template <std::size_t N>
    [[nodiscard]] constexpr taken<fixed<N>> nth(std::uint64_t i) && noexcept;

    [[nodiscard, gnu::always_inline]] constexpr cursor again(std::uint64_t const n, budget &work) const noexcept
    {
        if (left() < n) [[unlikely]]
            return after_too_little_data(at, end);
        if (!work.spend(n)) [[unlikely]]
            return fail(error::too_little_data);
        return {at, at + static_cast<std::size_t>(n)};
    }

    [[nodiscard, gnu::always_inline]] constexpr cursor again(budget &work) const noexcept
    {
        if (!work.spend(left())) [[unlikely]]
            return fail(error::too_little_data);
        return {at, end};
    }

private:
    constexpr cursor(std::byte const *const a, std::byte const *const e) noexcept : at{a}, end{e}
    {
    }

    [[nodiscard, gnu::cold]] static constexpr cursor after_too_little_data(std::byte const *const a,
                                                                          std::byte const *const e) noexcept
    {
        return a != nullptr ? fail(error::too_little_data) : cursor{a, e};
    }

    std::byte const *at;
    std::byte const *end;

    template <std::size_t N>
    friend class fixed;
};

template <std::size_t N>
constexpr cursor fixed<N>::again(budget &work) const noexcept
{
    if (!work.spend(N)) [[unlikely]]
        return cursor::fail(error::too_little_data);
    return cursor{first_byte, first_byte + N};
}

template <class T>
struct taken {
    cursor rest;
    T value;
};

template <std::size_t N>
constexpr taken<fixed<N>> cursor::take() && noexcept
{
    if (left() < N) [[unlikely]]
        return {after_too_little_data(at, end), fixed<N>{}};
    return {cursor{at + N, end}, fixed<N>{at}};
}

constexpr taken<bytes> cursor::take(std::uint64_t const n) && noexcept
{
    if (left() < n) [[unlikely]]
        return {after_too_little_data(at, end), bytes{}};
    return {cursor{at + static_cast<std::size_t>(n), end}, bytes{at, at + static_cast<std::size_t>(n)}};
}

template <std::size_t N>
[[gnu::always_inline]] constexpr taken<fixed<N>> cursor::nth(std::uint64_t const i) && noexcept
{
    static_assert(N != 0, "A block of the run has a size.");
    if (left() / N <= i) [[unlikely]]
        return {after_too_little_data(at, end), fixed<N>{}};
    std::size_t const before = static_cast<std::size_t>(i) * N;
    return {cursor{at + before + N, end}, fixed<N>{at + before}};
}

constexpr taken<cursor> cursor::enter(std::uint64_t const n) && noexcept
{
    if (left() < n) [[unlikely]]
        return {after_too_little_data(at, end), after_too_little_data(at, end)};
    return {cursor{at + static_cast<std::size_t>(n), end}, cursor{at, at + static_cast<std::size_t>(n)}};
}

template <class Read>
constexpr auto read_with_new_budget(std::string_view const input, Read const &read) noexcept(
    noexcept(read(std::declval<cursor>(), std::declval<budget &>())))
{
    budget work{input.size()};
    if consteval {
        std::vector<std::byte> copy(input.size() + zero_bytes<1>.size());
        std::ranges::transform(input, copy.begin(), [](char const text) { return static_cast<std::byte>(text); });
        return read(cursor::over(std::span(copy).first(input.size()), work), work);
    }
    return read(cursor::over(std::as_bytes(std::span(input)), work), work);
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

    static constexpr head of(unsigned const major, unsigned const info, std::uint64_t const argument) noexcept
    {
        return {argument, static_cast<std::uint8_t>(major << additional_information_bits | info)};
    }

    constexpr std::size_t size() const noexcept
    {
        unsigned const i = info();
        if (i < one_byte_argument || i > eight_byte_argument)
            return initial_byte_size;
        return initial_byte_size + (std::size_t{1} << (i - one_byte_argument));
    }
};

[[nodiscard, gnu::cold]] constexpr cursor refuse_head(std::uint8_t const initial) noexcept
{
    head const h{0, initial};
    bool const is_indefinite_length = h.info() == head::indefinite_length &&
                                      h.major() >= head::major_byte_string && h.major() <= head::major_map;
    return cursor::fail(is_indefinite_length ? error::indefinite_length : error::syntax_error);
}

template <std::unsigned_integral Argument>
[[nodiscard, gnu::always_inline]] constexpr std::uint64_t read_argument_near_end(cursor const &c) noexcept
{
    fixed<head::initial_byte_size + sizeof(Argument)> exact;
    if (!c.peek(exact)) [[unlikely]]
        return 0;
    return exact.template part<head::initial_byte_size, sizeof(Argument)>().template big_endian<Argument>();
}

[[nodiscard, gnu::always_inline]] constexpr std::uint64_t read_argument_near_end(cursor const &c,
                                                                              unsigned const info) noexcept
{
    if (info == head::one_byte_argument)
        return read_argument_near_end<std::uint8_t>(c);
    if (info == head::two_byte_argument)
        return read_argument_near_end<std::uint16_t>(c);
    if (info == head::four_byte_argument)
        return read_argument_near_end<std::uint32_t>(c);
    return 0;
}

template <std::unsigned_integral Argument>
[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head_with(cursor c, std::uint8_t const initial) noexcept
{
    auto [rest, exact] = std::move(c).template take<head::initial_byte_size + sizeof(Argument)>();
    if (!rest) [[unlikely]]
        return {std::move(rest), head{}};
    head const h{exact.template part<head::initial_byte_size, sizeof(Argument)>().template big_endian<Argument>(), initial};
    if (sizeof(Argument) == sizeof(std::uint8_t) && h.is_reserved_simple_value()) [[unlikely]]
        return {refuse_head(initial), head{}};
    return {std::move(rest), h};
}

[[nodiscard, gnu::always_inline]] constexpr taken<head> read_head(cursor c) noexcept
{
    fixed<head::initial_byte_size> first;
    if (!c.peek(first)) [[unlikely]]
        return {std::move(c).skip(head::initial_byte_size), head{}};
    std::uint8_t const initial = std::to_integer<std::uint8_t>(first.byte<0>());
    unsigned const info = initial & head::additional_information_mask;
    if (info < head::one_byte_argument)
        return {std::move(c).skip(head::initial_byte_size), head{info, initial}};
    if (info > head::eight_byte_argument) [[unlikely]]
        return {refuse_head(initial), head{}};
    if (info == head::one_byte_argument)
        return read_head_with<std::uint8_t>(std::move(c), initial);
    std::size_t const argument_size = std::size_t{1} << (info - head::one_byte_argument);
    unsigned const unused_bits = bits_per_byte * static_cast<unsigned>(sizeof(std::uint64_t) - argument_size);
    fixed<head::widest_size> wide;
    std::uint64_t argument;
    if (c.peek(wide)) [[likely]]
        argument = wide.part<head::initial_byte_size, sizeof(std::uint64_t)>().big_endian<std::uint64_t>() >> unused_bits;
    else
        argument = read_argument_near_end(c, info);
    head const h{argument, initial};
    cursor rest = std::move(c).skip(head::initial_byte_size + argument_size);
    if (!rest) [[unlikely]]
        return {std::move(rest), head{}};
    if (h.is_reserved_simple_value()) [[unlikely]]
        return {refuse_head(initial), head{}};
    return {std::move(rest), h};
}

template <bool Wide>
class sink
{
public:
    static constexpr std::size_t room_of_wide_store = sizeof(std::uint64_t);

    sink(sink const &) = delete;
    sink &operator=(sink const &) = delete;
    constexpr sink(sink &&) noexcept = default;
    constexpr sink &operator=(sink &&) noexcept = default;

    constexpr explicit operator bool() const noexcept
    {
        return at != nullptr;
    }

    [[nodiscard]] constexpr sink put(bytes const run) && noexcept
    {
        if (left() < run.size()) [[unlikely]]
            return fail();
        return {std::copy(run.first, run.last, at), end};
    }

    template <std::size_t N>
    [[nodiscard]] constexpr sink put(std::array<std::byte, N> const &value) && noexcept
    {
        if (left() < N) [[unlikely]]
            return fail();
        return {std::copy_n(value.begin(), N, at), end};
    }

    template <class B, std::size_t Extent>
        requires std::same_as<B, char> || std::same_as<B, unsigned char> || std::same_as<B, std::byte>
    [[nodiscard]] sink put(std::span<B const, Extent> const run) && noexcept
    {
        std::span<std::byte const> const from = std::as_bytes(run);
        if (left() < from.size()) [[unlikely]]
            return fail();
        return {std::copy(from.begin(), from.end(), at), end};
    }

    template <class B, std::size_t Extent, class Write>
        requires std::same_as<B, char> || std::same_as<B, unsigned char> || std::same_as<B, std::byte>
    [[nodiscard]] static constexpr bool write_into(std::span<B, Extent> const out, std::size_t &used, Write const &write) noexcept(
        noexcept(write(std::declval<sink>())))
    {
        std::byte *const first = first_of(out);
        if (first == nullptr || used > out.size()) [[unlikely]]
            return false;
        sink const rest = write(sink{first + used, first + out.size()});
        if (!rest) [[unlikely]]
            return false;
        used = static_cast<std::size_t>(rest.at - first);
        return true;
    }

    template <class Container, class Write>
        requires Wide
    [[nodiscard]] static bool append_to(Container &out, std::size_t const bound, Write const &write)
    {
        std::size_t const kept = out.size();
        std::size_t const grown = saturating_add(saturating_add(kept, bound), room_of_wide_store);
        if (grown > out.max_size()) [[unlikely]]
            return false;
        if constexpr (noexcept(write(std::declval<sink>())) && requires { out.resize_and_overwrite(grown, overwrite<Container, Write>{write, kept, false}); }) {
            overwrite<Container, Write> op{write, kept, false};
            out.resize_and_overwrite(grown, std::ref(op));
            return op.written;
        } else {
            out.resize(grown);
            struct window {
                Container &container;
                std::size_t used;

                ~window()
                {
                    container.resize(used);
                }
            } whole{out, kept};
            std::byte *const first = first_of(std::span(out));
            sink const rest = write(sink{first + kept, first + grown});
            if (!rest) [[unlikely]]
                return false;
            whole.used = static_cast<std::size_t>(rest.at - first);
            return true;
        }
    }

private:
    constexpr sink(std::byte *const a, std::byte *const e) noexcept : at{a}, end{e}
    {
    }

    template <class Container, class Write>
    struct overwrite {
        Write const &write;
        std::size_t kept;
        bool written;

        std::size_t operator()(std::ranges::range_value_t<Container> *const data, std::size_t const size) noexcept
        {
            std::byte *const first = reinterpret_cast<std::byte *>(data);
            sink const rest = write(sink{first + kept, first + size});
            written = static_cast<bool>(rest);
            return written ? static_cast<std::size_t>(rest.at - first) : kept;
        }
    };

    [[nodiscard, gnu::cold]] static constexpr sink fail() noexcept
    {
        return {nullptr, nullptr};
    }

    constexpr std::size_t left() const noexcept
    {
        return static_cast<std::size_t>(end - at);
    }

    template <class B, std::size_t Extent>
    static constexpr std::byte *first_of(std::span<B, Extent> const out) noexcept
    {
        if constexpr (std::same_as<B, std::byte>)
            return out.data();
        else
            return std::as_writable_bytes(out).data();
    }

    template <std::size_t N>
    [[nodiscard]] constexpr sink put_wide(std::array<std::byte, N> const &value, std::size_t const used) && noexcept
    {
        if (Wide && left() >= N) [[likely]] {
            std::copy_n(value.begin(), N, at);
            return {at + used, end};
        }
        if (used > N || left() < used) [[unlikely]]
            return fail();
        return {std::copy_n(value.begin(), used, at), end};
    }

    std::byte *at;
    std::byte *end;

    template <bool W>
    friend constexpr sink<W> write_head(sink<W> s, head h) noexcept;
};

template <bool Wide>
[[nodiscard, gnu::always_inline]] constexpr sink<Wide> write_head(sink<Wide> s, head const h) noexcept
{
    std::size_t const size = h.size();
    std::size_t const argument_size = size - head::initial_byte_size;
    unsigned const unused_bits = bits_per_byte * static_cast<unsigned>(sizeof(std::uint64_t) - argument_size);
    std::uint64_t const aligned = argument_size == 0 ? 0 : h.argument << unused_bits;
    std::uint64_t const wire = std::endian::native == std::endian::little ? std::byteswap(aligned) : aligned;
    std::array<std::byte, sizeof(std::uint64_t)> const argument = std::bit_cast<std::array<std::byte, sizeof(std::uint64_t)>>(wire);
    std::array<std::byte, head::widest_size> wide{};
    wide[0] = std::byte{h.initial};
    std::copy(argument.begin(), argument.end(), wide.begin() + head::initial_byte_size);
    return std::move(s).put_wide(wide, size);
}

static_assert(sizeof(sink<false>) == 2 * sizeof(std::byte *) && sizeof(sink<true>) == 2 * sizeof(std::byte *) &&
                  std::is_trivially_copyable_v<sink<true>> && !std::is_copy_constructible_v<sink<true>> &&
                  !std::is_copy_assignable_v<sink<false>> && !std::is_copy_constructible_v<sink<false>> &&
                  std::is_nothrow_move_constructible_v<sink<true>> &&
                  !std::is_constructible_v<sink<true>, std::byte *, std::byte *> &&
                  !std::is_constructible_v<sink<false>, std::byte *, std::byte *> &&
                  !std::is_constructible_v<sink<false>, std::span<std::byte>>,
              "A sink is two pointers. It moves and has no copy. Only the core makes a sink.");
static_assert(noexcept(write_head(std::declval<sink<true>>(), head{})) &&
                  noexcept(write_head(std::declval<sink<false>>(), head{})) &&
                  noexcept(std::declval<sink<false>>().put(bytes{})),
              "No write of the core throws.");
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
static_assert(noexcept(read_head(std::declval<cursor>())) && noexcept(std::declval<cursor>().take(std::uint64_t{})) &&
                  noexcept(std::declval<cursor>().skip(std::uint64_t{})) && noexcept(cursor::fail(error::too_little_data)) &&
                  noexcept(std::declval<cursor>().enter(std::uint64_t{})),
              "No read of the core throws.");

}

}

#if defined(__clang__)
#pragma clang unsafe_buffer_usage end
#endif
