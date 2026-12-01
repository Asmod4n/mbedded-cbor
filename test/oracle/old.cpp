// The library of commit 200bd3b0 behind the functions of oracle.hpp. The build gives this file the include
// directory of that commit and -Dcbor=cbor_200bd3b0.
#include "read.hpp"

oracle::reading oracle::item_size_of_200bd3b0(std::string_view const encoded)
{
    return read_item_size(encoded);
}

oracle::sequence_reading oracle::sequence_of_200bd3b0(std::string_view const encoded)
{
    return read_sequence(encoded);
}

oracle::value_reading oracle::value_of_200bd3b0(std::size_t const kind, std::string_view const encoded)
{
    return kinds_of_read.at(kind).read(encoded);
}

oracle::tree_reading oracle::decode_of_200bd3b0(std::string_view const encoded)
{
    return read_decode(encoded);
}

oracle::tree_reading oracle::decode_cycles_of_200bd3b0(std::string_view const encoded)
{
    return read_decode_cycles(encoded);
}

oracle::tree_reading oracle::parse_edn_of_200bd3b0(std::string_view const text)
{
    return read_parse_edn(text);
}
