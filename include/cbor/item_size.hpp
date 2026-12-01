/**
 * @file
 * Gives the length in bytes of the first CBOR data item in a buffer.
 * Goes from head to head and copies nothing. Gives an error for an
 * item of indefinite length.
 * https://www.rfc-editor.org/rfc/rfc8949#section-3
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>
#include <type_traits>
#include <utility>

#include "core.hpp"
#include "error.hpp"
#include "validity.hpp"
#include "head.hpp"
#include "ref.hpp"
#include "result.hpp"

namespace cbor
{

namespace detail
{

template <bool Reflected>
class basic_generic;
class reflection;

}

struct lazy;

class sequence;

struct lazy_elements;

struct lazy_entries;

namespace detail
{

class well_formedness
{
    template <bool Checked = true>
    [[nodiscard, gnu::always_inline]] static constexpr cursor skip_item(cursor c) noexcept
    {
        return skip_item<Checked>(std::move(c), [](std::uint64_t) noexcept {});
    }

    template <bool Checked = true, class SeeTag>
    [[nodiscard, gnu::always_inline]] static constexpr cursor skip_item(cursor c, SeeTag const &see_tag) noexcept(
        noexcept(see_tag(std::uint64_t{})))
    {
        pending open;
        for (;;) {
            auto [rest, h] = read_head(std::move(c));
            if (!rest) [[unlikely]]
                return std::move(rest);
            auto const major = static_cast<major_type>(h.major());
            if (major == major_type::byte_string || major == major_type::text_string) {
                if (error const exceeded = validity::check_argument<Checked>(major, h.argument).error_or(error{});
                    exceeded != error{}) [[unlikely]]
                    return cursor::fail(exceeded);
                c = std::move(rest).skip(h.argument);
                if (!c) [[unlikely]]
                    return c;
            } else if (major == major_type::array || major == major_type::map) {
                if (error const exceeded = validity::check_argument<Checked>(major, h.argument).error_or(error{});
                    exceeded != error{}) [[unlikely]]
                    return cursor::fail(exceeded);
                bool const fits = major == major_type::map ? open.add_pairs(h.argument, rest)
                                                           : open.add(h.argument, rest);
                if (!fits) [[unlikely]]
                    return cursor::fail(error::too_little_data);
                c = std::move(rest);
            } else if (major == major_type::tag) {
                if (!open.add(1, rest)) [[unlikely]]
                    return cursor::fail(error::too_little_data);
                see_tag(h.argument);
                c = std::move(rest);
            } else {
                c = std::move(rest);
            }
            if (open.none())
                return c;
            open.one_done();
        }
    }

    static constexpr std::expected<std::size_t, error> item_size_or_error(std::string_view const encoded) noexcept
    {
        auto const size_of_the_item = [size = encoded.size()] [[gnu::always_inline]] (
                                          cursor c, budget &) noexcept -> std::expected<std::size_t, error> {
            cursor const after = skip_item<true>(std::move(c));
            if (!after) [[unlikely]]
                return std::unexpected(after.kind());
            return size - after.left();
        };
        return read_with_new_budget(encoded, size_of_the_item);
    }

    friend constexpr result<std::size_t> cbor::item_size(std::string_view encoded);

    friend class cbor::sequence;

    friend struct cbor::lazy;

    template <bool Reflected>
    friend class basic_generic;

    friend class reflection;

    friend struct cbor::lazy_elements;

    friend struct cbor::lazy_entries;

    friend class cbor::path;

    friend class cbor::sequence_reader;

    friend class validity;

    friend class canonical_ids;
};

}

/**
 * @brief Gives the size in bytes of the first item in @p encoded.
 *
 * Checks that the item is well-formed. Bytes after the item do not change the result.
 * The call does not recurse: an item of any depth gives its size.
 *
 * @code{.example}
 * bytes: 82 01 02 07
 * call: cbor::item_size(bytes)
 * result: 3
 * @endcode
 *
 * @retval too_little_data the bytes end before the item ends
 * @retval syntax_error a head is not well-formed
 * @retval indefinite_length a head uses indefinite length
 * @retval string_length_exceeded a string is longer than `limits::string_length`
 * @retval container_elements_exceeded the count of an array or a map is greater than `limits::container_elements`
 * @complexity O(n) time, n the bytes of the item. O(1) memory. No allocation.
 * @snippet doc_reference_tools.cpp item_size
 * @see cbor::sequence
 *
 * @ingroup tools
 */
constexpr result<std::size_t> item_size(std::string_view const encoded)
{
    return result<std::size_t>(detail::well_formedness::item_size_or_error(encoded));
}

/**
 * @brief Gives the size in bytes of the first data item in a range of bytes.
 * @ingroup tools
 */
template <borrowed_range_of_bytes Encoded>
    requires(!std::is_array_v<std::remove_cvref_t<Encoded>>)
result<std::size_t> item_size(Encoded &&encoded)
{
    return item_size(detail::chars_of(encoded));
}

/**
 * @brief Does not compile: a `char const *`, a `char *` and a `char` array give no length of the bytes of CBOR, which can hold a NUL.
 * @ingroup tools
 */
template <detail::c_string P>
result<std::size_t> item_size(P &&) =
    CBOR_DELETE("cbor: a char pointer or a char array gives no length of the bytes of CBOR, "
                "which can hold a NUL; pass std::string_view(arr, N) or a std::span of the bytes");

}
