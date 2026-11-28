// Gives cbor::typed_array, a typed array tag and its bytes. Gives the
// tag numbers 64 to 87 and the bit fields of a typed array tag.
// https://www.rfc-editor.org/rfc/rfc8746#section-2
#pragma once

#include "error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace cbor
{

namespace detail
{

class heads;
class reflection;
class validity;

}

struct typed_array {
    std::uint64_t tag;
    std::span<std::byte const> bytes;
};

class rfc8746
{
    enum class tag_number : std::uint64_t {
        typed_array_first = 64,
        typed_array_reserved = 76,
        float128_big_endian = 83,
        float128_little_endian = 87,
        typed_array_last = 87
    };

    enum class bit_field : std::uint8_t { ll = 0, e = 2, s = 3, f = 4 };

    friend class detail::validity;

    friend class detail::heads;

    friend class detail::reflection;

    friend struct lazy;
};

}
