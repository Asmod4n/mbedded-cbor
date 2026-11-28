// Gives the surrogate pairs of UTF-16 to cbor::detail::extended_diagnostic_notation and
// cbor::detail::dom::reader.
// https://www.rfc-editor.org/rfc/rfc2781
#pragma once

#include "error.hpp"

#include <cstdint>

namespace cbor
{

namespace detail
{

class extended_diagnostic_notation;

namespace dom
{

class reader;

}

}

class rfc2781
{
    static constexpr std::uint32_t high_surrogate_first = 0xd800;

    static constexpr std::uint32_t low_surrogate_first = 0xdc00;

    static constexpr std::uint32_t low_surrogate_last = 0xdfff;

    static constexpr std::uint32_t surrogate_pair_first = 0x10000;

    static constexpr int surrogate_bits = 10;

    friend class detail::extended_diagnostic_notation;
    friend class detail::dom::reader;
};

}
