// Reads every file of the directories that it gets, whole and cut at each length up to a bound, with the
// calls of lazy_read.hpp of this tree and of commit 200bd3b0: every public function of cbor::lazy at every
// node of the item, a fixed set of paths, and cbor::sequence_reader fed in pieces. The two texts of a call
// are equal: the same values and the same errors. A difference that is meant stands in known_difference_of
// with its reason. The program prints each other difference and fails.
// usage: lazy_oracle <part> <parts> <directory>...   reads each file whose place in its directory, counted
// from 0 and divided by <parts>, leaves <part>. So several runs share the files, and each run stays short.
#include "lazy_read.hpp"

#include "lazy_oracle.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{

// A file is also read cut at each length up to this bound.
constexpr std::size_t longest_cut = 32;

// The place of the first directory in the arguments, and the base of the two numbers before it.
constexpr std::size_t first_directory = 3;
constexpr int decimal = 10;

// A difference shows each text from its first different character, up to this length.
constexpr std::size_t longest_text_shown = 160;

// The sizes of the pieces that cbor::sequence_reader is fed with.
constexpr auto pieces = std::to_array<std::size_t>({1, 3, 4096});

// The text of the error nesting_depth_exceeded. A reader that recurses stops where the stack of its thread
// ends. This side builds with a sanitizer and the old side builds without one, so the two sides have frames
// of different sizes and stop at different depths.
constexpr std::string_view depth_error = "E4 ";

// The text of the error too_little_data of cbor::lazy::to_item.
constexpr std::string_view tree_cut_error = "X1";

struct counts {
    std::size_t inputs;
    std::size_t calls;
    std::size_t other_depth;
    std::size_t cut_trees;
    std::size_t differences;
};

enum class known_difference { none, other_depth, cut_tree };

// The differences that are meant. Two exist.
// One: a reader that recurses gives nesting_depth_exceeded at a depth that the size of its frames sets.
// Two: cbor::lazy::to_item decodes with cbor::decode. The decoder of commit 200bd3b0 did not compare the
// content of a tag with the bytes left, and the read core does. So an input with more open items than bytes
// and a second fault gave the second fault before, and gives too_little_data now. The oracle of decode holds
// the same difference. Every other word of the two texts is equal.
known_difference known_difference_of(std::string_view now, std::string_view before)
{
    static_assert(static_cast<int>(cbor::error::nesting_depth_exceeded) == 4,
                  "depth_error holds the number of nesting_depth_exceeded.");
    static_assert(static_cast<int>(cbor::error::too_little_data) == 1,
                  "tree_cut_error holds the number of too_little_data.");
    if (now == "threw" || before == "threw")
        return known_difference::none;
    if (now.contains(depth_error) || before.contains(depth_error))
        return known_difference::other_depth;
    while (!now.empty() && !before.empty()) {
        std::string_view const word_now = now.substr(0, now.find(' '));
        std::string_view const word_before = before.substr(0, before.find(' '));
        if (word_now != word_before && (word_now != tree_cut_error || !word_before.starts_with('X')))
            return known_difference::none;
        now.remove_prefix(std::min(now.size(), word_now.size() + 1));
        before.remove_prefix(std::min(before.size(), word_before.size() + 1));
    }
    return now.empty() && before.empty() ? known_difference::cut_tree : known_difference::none;
}

void compare(std::string_view const name, std::size_t const length, std::string_view const call,
             std::string const &now, std::string const &before, counts &seen)
{
    ++seen.calls;
    if (now == before && now != "threw")
        return;
    if (known_difference const known = known_difference_of(now, before); known != known_difference::none) {
        seen.other_depth += known == known_difference::other_depth;
        seen.cut_trees += known == known_difference::cut_tree;
        return;
    }
    ++seen.differences;
    auto const first = std::ranges::mismatch(now, before);
    auto const at = static_cast<std::size_t>(first.in1 - now.begin());
    std::size_t const from = at > longest_text_shown / 2 ? at - longest_text_shown / 2 : 0;
    std::println("DIFFERENCE {} cut at {}: {} differs at {}: now {:?}, before {:?}", name, length, call, at,
                 std::string_view(now).substr(from, longest_text_shown),
                 std::string_view(before).substr(std::min(from, before.size()), longest_text_shown));
}

void compare(std::string_view const name, std::size_t const length, std::string_view const encoded,
             counts &seen)
{
    ++seen.inputs;
    compare(name, length, "lazy", read_lazy(encoded), oracle::lazy_of_200bd3b0(encoded), seen);
    compare(name, length, "paths", read_paths(encoded), oracle::paths_of_200bd3b0(encoded), seen);
    for (std::size_t const piece : pieces)
        compare(name, length, "sequence_reader", read_sequence_reader(encoded, piece),
                oracle::sequence_reader_of_200bd3b0(encoded, piece), seen);
}

}

int main(int const argc, char const *const *const argv)
{
    std::span const arguments(argv, static_cast<std::size_t>(argc));
    if (arguments.size() < first_directory + 1) {
        std::println("usage: lazy_oracle <part> <parts> <directory>...");
        return EXIT_FAILURE;
    }
    std::size_t const part = std::strtoull(arguments[1], nullptr, decimal);
    std::size_t const parts = std::max(std::strtoull(arguments[2], nullptr, decimal), 1ULL);
    counts seen{};
    std::size_t files = 0;
    for (std::string_view const directory : arguments.subspan(first_directory)) {
        std::vector<std::filesystem::path> sorted;
        for (auto const &entry : std::filesystem::directory_iterator(directory))
            if (entry.is_regular_file())
                sorted.push_back(entry.path());
        std::ranges::sort(sorted);
        for (std::size_t place = part; place < sorted.size(); place += parts) {
            std::filesystem::path const &file = sorted[place];
            std::ifstream stream(file, std::ios::binary);
            std::string const whole{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
            std::string const name = file.filename().string();
            ++files;
            compare(name, whole.size(), whole, seen);
            for (std::size_t length = 0; length < whole.size() && length <= longest_cut; ++length) {
                // The cut has its own buffer of the exact size, so the sanitizer sees a read past it.
                std::string const cut = whole.substr(0, length);
                compare(name, length, cut, seen);
            }
        }
    }
    std::println(
        "oracle of lazy: {} files, {} inputs, {} calls, known differences: another depth {}, a cut tree "
        "{}; differences {}",
        files, seen.inputs, seen.calls, seen.other_depth, seen.cut_trees, seen.differences);
    return files != 0 && seen.differences == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
