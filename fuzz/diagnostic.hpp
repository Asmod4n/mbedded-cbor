// Gives the fuzz target of cbor::diagnostic_notation.
#pragma once

#include "common.hpp"

#include <cbor/decode.hpp>
#include <cbor/diagnostic_notation.hpp>
#include <cbor/dom.hpp>
#include <cbor/item_size.hpp>

#include <string_view>
#include <vector>

namespace fuzz
{

// diag2cbor and parse_edn read text from outside. Where diag2cbor gives bytes, they are one well-formed item. The text
// lies in a buffer of its exact size, so the address sanitizer sees a read past its end.
inline void edn_text(std::string_view const text)
{
    std::vector<char> const exact(text.begin(), text.end());
    std::string_view const edn(exact.begin(), exact.end());
    auto const bytes = cbor::diag2cbor(edn);
    if (bytes) {
        auto const end = cbor::item_size(*bytes);
        require(end.has_value() && *end == bytes->size());
    }
    (void)cbor::parse_edn(edn);
}

// diagnostic_notation writes the text of RFC 8949 8 for one data item. It appends to its own string while it reads
// the input, so a read of the input after an append must not reach freed memory; the address sanitizer sees that.
// Where decode reads the input as one item and no byte follows it, the diagnostic notation exists and is not empty.
// decode reads the first item of a sequence, and diagnostic_notation refuses bytes after the item.
// The input itself and the text that diagnostic_notation wrote are both read as extended diagnostic notation.
inline void diagnostic_target(std::string_view const input)
{
    auto const text = cbor::diagnostic_notation(input);
    auto const value = cbor::decode(input);
    auto const end = cbor::item_size(input);
    if (value && end && *end == input.size())
        require(text.has_value() && !text->empty());
    edn_text(input);
    if (text)
        edn_text(*text);
}

} // namespace fuzz
