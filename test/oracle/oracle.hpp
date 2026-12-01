// The oracle compares cbor::item_size, cbor::sequence, cbor::decode, cbor::decode_cycles, cbor::parse_edn and the
// decode of cbor::structs and cbor::schema of this tree with the same calls of commit 200bd3b0, the last commit
// before the read core. The old library is one translation unit of its own, built with -Dcbor=cbor_200bd3b0, so
// both libraries link into one program and no name of one meets a name of the other.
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
    // The count or the error of the same value into each other output, and the bytes that they wrote.
    std::string other;

    bool operator==(value_reading const &) const = default;
};

// What a decode gave: the error, or the value of the tree. The value stands twice, so that a fault of one
// writer does not hide a difference: as the text of cbor::to_edn and as the bytes of cbor::encode. The text
// also shows the content of each tag 24, which the bytes hold only as a byte string. The write part of the core is
// compared by the fields after threw.
struct tree_reading {
    int error;
    int error_of_edn;
    int error_of_encode;
    std::string edn;
    std::string encoded;
    bool threw;
    // The same tree into the other outputs of cbor::encode: after the bytes that a std::string already holds,
    // into a vector of std::byte, into a span of the exact size, into a span that is one byte too short and into
    // a span of no bytes. Each is the count that the call gave, or the negative number of its error. Then the
    // bytes that each wrote, and the bytes of the pieces of both overloads of cbor::encode_iov.
    long long appended;
    long long into_vector;
    long long into_exact_span;
    long long into_short_span;
    long long into_empty_span;
    long long error_of_pieces;
    long long error_of_pieces_of_owner;
    std::string outputs;
    std::string pieces;
    std::string pieces_of_owner;

    bool operator==(tree_reading const &) const = default;
};

tree_reading decode_of_200bd3b0(std::string_view encoded);
tree_reading decode_cycles_of_200bd3b0(std::string_view encoded);
tree_reading parse_edn_of_200bd3b0(std::string_view text);
reading item_size_of_200bd3b0(std::string_view encoded);
sequence_reading sequence_of_200bd3b0(std::string_view encoded);
value_reading value_of_200bd3b0(std::size_t kind, std::string_view encoded);

}
