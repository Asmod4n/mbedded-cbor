// A planted fault for the use-after-move test. The loop forgets "c = std::move(rest)". A cursor that was moved
// from is still good, so the loop compiles and reads the same head each time, and the work that it does has
// no bound in the input. The compiler does not see it; clang-tidy bugprone-use-after-move must. run.sh passes
// only when clang-tidy refuses this file.
// The file holds its own type that moves and has no copy, as the cursor of the library is no part of the
// public API.
#include <cstdint>
#include <utility>

namespace cbor::planted
{

struct cursor {
    cursor(cursor const &) = delete;
    cursor(cursor &&) noexcept = default;
    cursor &operator=(cursor &&) noexcept = default;

    std::uint64_t at;
};

struct head_read {
    cursor rest;
    std::uint64_t argument;
};

inline head_read read_head(cursor c) noexcept
{
    std::uint64_t const argument = c.at;
    return {std::move(c), argument};
}

inline constexpr int reads_of_the_same_head = 1000000;

inline std::uint64_t sum_of_the_same_head(cursor c) noexcept
{
    std::uint64_t sum = 0;
    for (int read = 0; read < reads_of_the_same_head; ++read) {
        auto [rest, argument] = read_head(std::move(c));
        sum += argument;
    }
    return sum;
}

}
