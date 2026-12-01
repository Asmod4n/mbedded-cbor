// The two calls that the oracle compares, written once. old.cpp includes this file with the library of commit
// 200bd3b0 behind the name cbor, and oracle.cpp includes it with the library of this tree. So both sides make
// the same calls, and a difference comes from the library.
#include <cbor/item_size.hpp>
#include <cbor/sequence.hpp>

#include <exception>
#include <memory>
#include <string>
#include <string_view>

#include "oracle.hpp"

namespace
{

oracle::reading read_item_size(std::string_view const encoded)
{
    try {
        auto const size = cbor::item_size(encoded);
        if (!size)
            return {static_cast<int>(size.error()), 0, false};
        return {0, *size, false};
    } catch (std::exception const &) {
        return {0, 0, true};
    }
}

oracle::sequence_reading read_sequence(std::string_view const encoded)
{
    try {
        auto const owner = std::make_shared<std::string const>(encoded);
        oracle::sequence_reading read{};
        for (auto const item : cbor::sequence(owner)) {
            if (!item) {
                read.error = static_cast<int>(item.error());
                break;
            }
            ++read.items;
            read.bytes += item->size();
        }
        return read;
    } catch (std::exception const &) {
        return {0, 0, 0, true};
    }
}

}
