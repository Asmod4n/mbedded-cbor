// A planted fault for the use-after-move test. The loop forgets "c = std::move(rest)". A cursor that was moved
// from is still good, so the loop compiles and reads the same head each time, and the work that it does has
// no bound in the input. The compiler does not see it; clang-tidy bugprone-use-after-move must. run.sh passes
// only when clang-tidy refuses this file.
#include <cbor/core.hpp>

#include <cstdint>
#include <utility>

namespace cbor::planted
{

inline constexpr int reads_of_the_same_head = 1000000;

inline std::uint64_t sum_of_the_same_head(detail::cursor c) noexcept
{
    std::uint64_t sum = 0;
    for (int read = 0; read < reads_of_the_same_head; ++read) {
        auto [rest, h] = detail::read_head(std::move(c));
        sum += h.argument;
    }
    return sum;
}

}
