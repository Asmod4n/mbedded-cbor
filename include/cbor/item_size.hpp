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
    template <bool Checked>
    static std::expected<void, error> skip_item(detail::heads::decoder<Checked> &d)
    {
        std::uint64_t pending = 1;
        while (pending != 0) {
            --pending;
            std::uint64_t added = 0;
            if (auto const h = d.try_decode_head()) [[likely]] {
                if (h->major == major_type::byte_string || h->major == major_type::text_string) [[likely]] {
                    if (auto const s = d.decode_string(h->argument); !s) [[unlikely]]
                        return std::unexpected(s.error());
                    continue;
                }
                if (h->major == major_type::array)
                    added = detail::validity::count_enclosed_data_items(major_type::array, h->argument);
                else if (h->major == major_type::map)
                    added = detail::validity::count_enclosed_data_items(major_type::map, h->argument);
                else
                    continue;
            } else {
                auto const slow = d.decode_head();
                if (!slow) [[unlikely]]
                    return std::unexpected(slow.error());
                switch (slow->major) {
                case major_type::byte_string:
                case major_type::text_string:
                    if (auto const s = d.decode_string(slow->argument); !s) [[unlikely]]
                        return std::unexpected(s.error());
                    continue;
                case major_type::array:
                case major_type::map:
                case major_type::tag:
                    added = detail::validity::count_enclosed_data_items(slow->major, slow->argument);
                    break;
                default:
                    continue;
                }
            }
            auto const sum = detail::validity::checked_add(pending, added);
            if (!sum) [[unlikely]]
                return std::unexpected(error::too_little_data);
            if (auto const r = detail::validity::check_bytes_left(*sum, d.encoded.size()); !r) [[unlikely]]
                return std::unexpected(r.error());
            pending = *sum;
        }
        return {};
    }

    template <bool Checked>
    CBOR_ALWAYS_INLINE static std::expected<void, error> skip_items(detail::heads::decoder<Checked> &d,
                                                                    std::uint64_t const count)
    {
        if constexpr (!Checked) {
            for (std::uint64_t i = 0; i < count; ++i)
                if (auto const r = skip_item(d); !r) [[unlikely]]
                    return r;
            return {};
        }
        detail::heads::decoder<false> unlimited{d.encoded};
        for (std::uint64_t i = 0; i < count; ++i)
            if (auto const r = skip_item(unlimited); !r) [[unlikely]]
                return r;
        d.encoded = unlimited.encoded;
        return {};
    }

    static std::expected<std::size_t, error> item_size_or_error(std::string_view const encoded)
    {
        detail::heads::decoder<true> d{encoded};
        if (auto const r = skip_item(d); !r) [[unlikely]]
            return std::unexpected(r.error());
        return std::to_underlying(detail::validity::distance(encoded, d.encoded));
    }

    friend result<std::size_t> cbor::item_size(std::string_view encoded);

    friend class cbor::sequence;

    friend class detail::validity;

    friend struct cbor::lazy;

    friend struct cbor::lazy_elements;

    friend struct cbor::lazy_entries;

    friend class cbor::path;

    friend class detail::canonical_ids;

    template <bool>
    friend class detail::basic_generic;

    friend class detail::reflection;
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
inline result<std::size_t> item_size(std::string_view const encoded)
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
