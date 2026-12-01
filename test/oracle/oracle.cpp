// Reads every file of the directories that it gets, whole and cut at each length up to a bound, with
// cbor::item_size, cbor::sequence, cbor::decode and cbor::decode_cycles of this tree and of commit 200bd3b0. Both
// succeed with equal sizes, counts and values, or both fail with an error of the same class. A decode of both
// gives the same error, not only the same class. The text that cbor::to_edn gives for a whole file is read back
// with cbor::parse_edn of both, whole and cut at each length up to a bound: the trees are equal, or the errors
// are equal. A difference that is meant stands in
// is_a_known_difference with its reason. The program prints each other difference and fails.
// Reads every whole file with every kind of read of read.hpp too: the decode of cbor::structs and of cbor::schema
// into a C++ value. Both libraries give the same error, or values that the encoder writes as the same bytes. A kind
// that reads through adopt, view and at_path of cbor::schema gives the text of each value and each error. A file
// of the corpus is seldom a message of a kind, so the program also reads the message that the encoder wrote for
// each kind, whole, cut at each length, and with each byte changed in several ways.
#include "read.hpp"

#include <array>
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

// The text of a tree is also read cut at each length up to this bound.
constexpr std::size_t longest_cut_of_text = 100;

// A difference shows the text of a tree up to this length.
constexpr std::size_t longest_text_shown = 200;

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

// The differences of a decode that are meant. One exists. The decoder of commit 200bd3b0 counted the content
// of a tag as an item to come and did not compare the count with the bytes left; cbor::item_size of that
// commit did compare. The read core keeps the count of the items to come under the bytes left for every head.
// So an input that holds more open items than bytes after a tag, and a second fault after that tag, gave the
// second fault before, and gives too_little_data now. Such an input never gave a value.
bool is_a_known_difference(oracle::tree_reading const &now, oracle::tree_reading const &before)
{
    return !now.threw && !before.threw && now.error == static_cast<int>(cbor::error::too_little_data) &&
           before.error != 0;
}

struct counts {
    std::size_t decodes_with_a_known_difference;
    std::size_t texts;
    std::size_t inputs;
    std::size_t both_read;
    std::size_t both_failed;
    std::size_t other_error_of_one_class;
    std::size_t differences;
    std::size_t value_inputs;
    std::size_t both_gave_a_value;
    std::size_t both_gave_an_error;
    std::size_t value_differences;
};

// The changes of one byte of a message: the next value, the other major type, the other half of the additional
// information, and the byte with every bit set. They turn a head into another head, a length into a longer one
// and a value into a break code.
constexpr std::array<unsigned char, 3> changes_by_xor{0x01, 0x20, 0x80};
constexpr char every_bit_set = '\xff';

void compare_values_of_kind(std::size_t const kind, std::string_view const name, std::string_view const encoded,
                            counts &seen)
{
    ++seen.value_inputs;
    oracle::value_reading const now = kinds_of_read.at(kind).read(encoded);
    oracle::value_reading const before = oracle::value_of_200bd3b0(kind, encoded);
    if (now == before && !now.threw) {
        seen.both_gave_a_value += now.error == 0;
        seen.both_gave_an_error += now.error != 0;
        return;
    }
    ++seen.value_differences;
    std::println("DIFFERENCE {} of {} bytes read as {}: now error {} written {} bytes threw {}, before error {} "
                 "written {} bytes threw {}",
                 name, encoded.size(), kinds_of_read.at(kind).name, now.error, now.written.size(), now.threw,
                 before.error, before.written.size(), before.threw);
}

void compare_values(std::string_view const name, std::string_view const encoded, counts &seen)
{
    for (std::size_t kind = 0; kind < kinds_of_read.size(); ++kind)
        compare_values_of_kind(kind, name, encoded, seen);
}

void compare_the_message_of_each_kind(counts &seen)
{
    for (std::size_t kind = 0; kind < kinds_of_read.size(); ++kind) {
        std::string const message = kinds_of_read.at(kind).message();
        std::string_view const name = kinds_of_read.at(kind).name;
        compare_values_of_kind(kind, name, message, seen);
        // A message that its own kind does not read would leave the cuts and the changes with nothing to compare.
        if (kinds_of_read.at(kind).gives_a_text ? kinds_of_read.at(kind).read(message).written.starts_with('!')
                                                : kinds_of_read.at(kind).read(message).written != message) {
            ++seen.value_differences;
            std::println("DIFFERENCE the message of {} does not read to the value that wrote it", name);
        }
        for (std::size_t length = 0; length < message.size(); ++length)
            compare_values_of_kind(kind, name, message.substr(0, length), seen);
        for (std::size_t at = 0; at < message.size(); ++at) {
            for (unsigned char const change : changes_by_xor) {
                std::string changed = message;
                changed.at(at) = static_cast<char>(static_cast<unsigned char>(changed.at(at)) ^ change);
                compare_values_of_kind(kind, name, changed, seen);
            }
            std::string changed = message;
            changed.at(at) = every_bit_set;
            compare_values_of_kind(kind, name, changed, seen);
        }
    }
}

void compare_text(std::string_view const name, std::size_t const length, std::string_view const text,
                  counts &seen)
{
    ++seen.texts;
    oracle::tree_reading const now = read_parse_edn(text);
    oracle::tree_reading const before = oracle::parse_edn_of_200bd3b0(text);
    if (now == before && !now.threw)
        return;
    ++seen.differences;
    std::println(
        "DIFFERENCE {} text cut at {}: parse_edn of {:?} now error {} threw {} text {:?}, before error {} "
        "threw {} text {:?}, the bytes of encode are {}",
        name, length, text.substr(0, longest_text_shown), now.error, now.threw,
        now.edn.substr(0, longest_text_shown), before.error, before.threw,
        before.edn.substr(0, longest_text_shown), now.encoded == before.encoded ? "equal" : "not equal");
}

void compare_texts_of(std::string_view const name, std::string_view const encoded, counts &seen)
{
    for (std::string const &text :
         {oracle::decode_of_200bd3b0(encoded).edn, oracle::decode_cycles_of_200bd3b0(encoded).edn}) {
        if (text.empty())
            continue;
        compare_text(name, text.size(), text, seen);
        for (std::size_t length = 0; length < text.size() && length <= longest_cut_of_text; ++length) {
            std::string const cut = text.substr(0, length);
            compare_text(name, length, cut, seen);
        }
    }
}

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
    bool same_trees = true;
    for (bool const cycles : {false, true}) {
        oracle::tree_reading const tree_now = cycles ? read_decode_cycles(encoded) : read_decode(encoded);
        oracle::tree_reading const tree_before =
            cycles ? oracle::decode_cycles_of_200bd3b0(encoded) : oracle::decode_of_200bd3b0(encoded);
        if (tree_now == tree_before && !tree_now.threw)
            continue;
        if (is_a_known_difference(tree_now, tree_before)) {
            ++seen.decodes_with_a_known_difference;
            continue;
        }
        same_trees = false;
        std::println(
            "DIFFERENCE {} cut at {}: {} now error {} threw {} edn error {} encode error {} text {:?}, "
            "before error {} threw {} edn error {} encode error {} text {:?}, the bytes of encode are {}",
            name, length, cycles ? "decode_cycles" : "decode", tree_now.error, tree_now.threw,
            tree_now.error_of_edn, tree_now.error_of_encode, tree_now.edn.substr(0, longest_text_shown),
            tree_before.error, tree_before.threw, tree_before.error_of_edn, tree_before.error_of_encode,
            tree_before.edn.substr(0, longest_text_shown),
            tree_now.encoded == tree_before.encoded ? "equal" : "not equal");
    }
    if (!same_trees) {
        ++seen.differences;
        return;
    }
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
            compare_values(name, whole, seen);
            compare_texts_of(name, whole, seen);
            for (std::size_t length = 0; length < whole.size() && length <= longest_cut; ++length) {
                // The cut has its own buffer of the exact size, so the sanitizer sees a read past it.
                std::string const cut = whole.substr(0, length);
                compare(name, length, cut, seen);
            }
        }
    }
    compare_the_message_of_each_kind(seen);
    std::println("oracle: {} files, {} inputs, both read {}, both failed {}, another error of one class {}, "
                 "decodes with a known difference {}, texts {}, differences {}",
                 files, seen.inputs, seen.both_read, seen.both_failed, seen.other_error_of_one_class,
                 seen.decodes_with_a_known_difference, seen.texts, seen.differences);
    std::println("oracle of values: {} kinds of read, {} inputs, both gave a value {}, both gave an error {}, "
                 "differences {}",
                 kinds_of_read.size(), seen.value_inputs, seen.both_gave_a_value, seen.both_gave_an_error,
                 seen.value_differences);
    return files != 0 && seen.differences == 0 && seen.value_differences == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
