// A header with faults that the allow list test must find. It is never a part of the library. run.sh puts it
// on a list of ported headers and passes only when check.py refuses each fault. The faults are the ones that a
// test on tokens does not see: none of them holds a pointer step in its text. The one cast of C stands in a template
// with an argument of an enum type, where clang writes the argument as a cast of C too.
#pragma once

#include <cstddef>
#include <ranges>
#include <span>
#include <string_view>

namespace cbor::planted
{

inline constexpr std::size_t bytes_of_a_span_that_no_check_made = 64;

// A span from an iterator and a count: a constructor claims bytes that no comparison proved.
inline std::size_t span_from_an_iterator_and_a_count(std::span<std::byte const> const bytes)
{
    std::span<std::byte const> const claimed{bytes.begin(), bytes_of_a_span_that_no_check_made};
    return claimed.size();
}

// A template that the unit never instantiates: only the dependent names of its body show the steps.
template <class View>
auto step_in_a_template_with_no_instance(View view, std::size_t const count)
{
    view.remove_prefix(count);
    return view.front();
}

// A template with an instance: the subscript goes through a dependent type.
template <class View>
auto subscript_through_a_dependent_type(View const view, std::size_t const index)
{
    return view[index];
}

inline char instance_of_the_subscript(std::string_view const text, std::size_t const index)
{
    return subscript_through_a_dependent_type(text, index);
}

// A cast of C in a template that takes an enum: the cast of the text is a fault, and the argument is not.
enum class width : unsigned char { narrow, wide };

template <width W>
std::size_t cast_of_c_beside_an_enum_argument(double const value)
{
    return (std::size_t)value + (W == width::wide ? 1 : 0);
}

inline std::size_t instance_of_the_cast_of_c(double const value)
{
    return cast_of_c_beside_an_enum_argument<width::wide>(value);
}

// A range adaptor steps over bytes with no comparison.
inline std::size_t step_by_a_range_adaptor(std::span<std::byte const> const bytes, std::size_t const count)
{
    std::size_t sum = 0;
    for (std::byte const b : bytes | std::views::drop(count))
        sum += std::to_integer<std::size_t>(b);
    return sum;
}

}
