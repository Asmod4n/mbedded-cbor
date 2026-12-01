// The library of commit 200bd3b0 behind the two functions of oracle.hpp. The build gives this file the include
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
