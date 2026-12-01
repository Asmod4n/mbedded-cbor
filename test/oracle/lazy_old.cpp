// The library of commit 200bd3b0 behind the functions of lazy_oracle.hpp. The build gives this file the
// include directory of that commit and -Dcbor=cbor_200bd3b0.
#include "lazy_read.hpp"

#include "lazy_oracle.hpp"

std::string oracle::lazy_of_200bd3b0(std::string_view const encoded)
{
    return read_lazy(encoded);
}

std::string oracle::paths_of_200bd3b0(std::string_view const encoded)
{
    return read_paths(encoded);
}

std::string oracle::sequence_reader_of_200bd3b0(std::string_view const encoded, std::size_t const piece)
{
    return read_sequence_reader(encoded, piece);
}
