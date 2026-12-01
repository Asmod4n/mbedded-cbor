// The oracle compares cbor::item_size, cbor::sequence and the decode of cbor::structs and cbor::schema of this tree
// with the same calls of commit 200bd3b0, the last commit before the read core. The old library is one translation
// unit of its own, built with -Dcbor=cbor_200bd3b0, so both libraries link into one program and no name of one
// meets a name of the other.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace oracle
{

// What one call gave. An error is its number in cbor::error, and 0 says that the call gave a value. A call
// that threw gave neither: input never throws, so the comparison shows such a call as a difference.
struct reading {
    int error;
    std::size_t size;
    bool threw;
};

// What a loop over a sequence gave: the count of its items, the sum of their sizes and the error of the item
// that ended the loop.
struct sequence_reading {
    std::size_t items;
    std::size_t bytes;
    int error;
    bool threw;
};

// What a decode into a C++ value gave: the error, or the bytes that the encoder writes for the value.
struct value_reading {
    int error;
    std::string written;
    bool threw;

    bool operator==(value_reading const &) const = default;
};

reading item_size_of_200bd3b0(std::string_view encoded);
sequence_reading sequence_of_200bd3b0(std::string_view encoded);
value_reading value_of_200bd3b0(std::size_t kind, std::string_view encoded);

}
