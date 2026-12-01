// Reads every file of the directories that it gets, whole and cut at each length up to a bound, with
// cbor::item_size and cbor::sequence of this tree and of commit 200bd3b0. Both succeed with equal sizes and
// counts, or both fail with an error of the same class. A difference that is meant stands in
// is_a_known_difference with its reason. The program prints each other difference and fails.
#include "read.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <string_view>

namespace
{

// A file is also read cut at each length up to this bound: a cut head and a cut string take the reader near
// the end of the input, which a whole file takes only at its last bytes.
constexpr std::size_t longest_cut = 600;

// The classes of RFC 8949 Appendix F and of the limits: the input ends too early, the input is not
// well-formed, the input is above a limit of the build. The exact error inside a class is reported apart.
enum class error_class { none, cut, not_well_formed, limit, other };

error_class class_of(int const error)
{
    if (error == 0)
        return error_class::none;
    switch (static_cast<cbor::error>(error)) {
    case cbor::error::too_little_data:
        return error_class::cut;
    case cbor::error::syntax_error:
    case cbor::error::indefinite_length:
        return error_class::not_well_formed;
    case cbor::error::string_length_exceeded:
    case cbor::error::container_elements_exceeded:
        return error_class::limit;
    default:
        return error_class::other;
    }
}

// The table of the differences that are meant. It is empty: the port changes no result.
bool is_a_known_difference(std::string_view, oracle::reading const &, oracle::reading const &)
{
    return false;
}

struct counts {
    std::size_t inputs;
    std::size_t both_read;
    std::size_t both_failed;
    std::size_t other_error_of_one_class;
    std::size_t differences;
};

void compare(std::string_view const name, std::size_t const length, std::string_view const encoded, counts &seen)
{
    ++seen.inputs;
    oracle::reading const now = read_item_size(encoded);
    oracle::reading const before = oracle::item_size_of_200bd3b0(encoded);
    bool const same_item = now.threw == before.threw && now.size == before.size &&
                           class_of(now.error) == class_of(before.error);
    oracle::sequence_reading const items_now = read_sequence(encoded);
    oracle::sequence_reading const items_before = oracle::sequence_of_200bd3b0(encoded);
    bool const same_sequence = items_now.threw == items_before.threw && items_now.items == items_before.items &&
                               items_now.bytes == items_before.bytes &&
                               class_of(items_now.error) == class_of(items_before.error);
    if ((same_item && same_sequence && !now.threw && !items_now.threw) ||
        is_a_known_difference(encoded, now, before)) {
        seen.both_read += now.error == 0;
        seen.both_failed += now.error != 0;
        seen.other_error_of_one_class += now.error != before.error || items_now.error != items_before.error;
        return;
    }
    ++seen.differences;
    std::println("DIFFERENCE {} cut at {}: item_size now error {} size {} threw {}, before error {} size {} threw {}; "
                 "sequence now items {} bytes {} error {} threw {}, before items {} bytes {} error {} threw {}",
                 name, length, now.error, now.size, now.threw, before.error, before.size, before.threw,
                 items_now.items, items_now.bytes, items_now.error, items_now.threw, items_before.items,
                 items_before.bytes, items_before.error, items_before.threw);
}

}

int main(int const argc, char const *const *const argv)
{
    counts seen{};
    std::size_t files = 0;
    for (std::string_view const directory : std::span(argv, static_cast<std::size_t>(argc)).subspan(1)) {
        for (auto const &entry : std::filesystem::directory_iterator(directory)) {
            if (!entry.is_regular_file())
                continue;
            std::ifstream stream(entry.path(), std::ios::binary);
            std::string const whole{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
            std::string const name = entry.path().filename().string();
            ++files;
            compare(name, whole.size(), whole, seen);
            for (std::size_t length = 0; length < whole.size() && length <= longest_cut; ++length) {
                // The cut has its own buffer of the exact size, so the sanitizer sees a read past it.
                std::string const cut = whole.substr(0, length);
                compare(name, length, cut, seen);
            }
        }
    }
    std::println("oracle: {} files, {} inputs, both read {}, both failed {}, another error of one class {}, "
                 "differences {}",
                 files, seen.inputs, seen.both_read, seen.both_failed, seen.other_error_of_one_class,
                 seen.differences);
    return files != 0 && seen.differences == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
