// The oracle of cbor::lazy, of cbor::at_path and of cbor::sequence_reader compares the calls of lazy_read.hpp
// of this tree with the same calls of commit 200bd3b0, the last commit before the read core. The old library
// is one translation unit of its own, built with -Dcbor=cbor_200bd3b0.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace oracle
{

std::string lazy_of_200bd3b0(std::string_view encoded);
std::string paths_of_200bd3b0(std::string_view encoded);
std::string sequence_reader_of_200bd3b0(std::string_view encoded, std::size_t piece);

}
