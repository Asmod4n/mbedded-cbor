/**
 * @file
 * Writes a described struct as Packed CBOR and reads it back. Reads a
 * member of fixed size at an offset that the compiler computes. decode
 * reads the whole struct into a cbor::ref.
 * https://datatracker.ietf.org/doc/html/draft-ietf-cbor-packed-19
 * https://www.rfc-editor.org/rfc/rfc8746
 */
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#ifdef __cpp_impl_reflection
#include <meta>
#elif __has_include(<boost/pfr.hpp>)
#include <boost/pfr.hpp>
#endif
#if __has_include(<stdfloat>)
#include <stdfloat>
#endif

#include "cbor_sets.hpp"
#include "notable_tags.hpp"
#include "packed_cbor.hpp"
#include "describe.hpp"
#include "encode.hpp"
#include "error.hpp"
#include "head.hpp"
#include "item_size.hpp"
#include "ref.hpp"
#include "result.hpp"
#include "rfc8746.hpp"
#include "rfc8943.hpp"
#include "rfc9581.hpp"
#include "path.hpp"
#include "validity.hpp"

namespace cbor
{

namespace detail
{

template <bool Reflected>
class basic_generic;
class pfr;

}

template <std::uint64_t Number, class T>
struct tagged_item {
    static_assert(!has_describe_members<T> && !(std::is_class_v<T> && std::is_aggregate_v<T> && !std::ranges::range<T>),
                  "the tag wrapper takes content that is not a struct; a struct carries its tag in cbor::describe_members.");
    static_assert(
        !detail::validity::tag_refused_by_value_types(Number),
        "the tag wrapper takes no tag 28 and no tag 29; structs and schema read no value under them.");
    static_assert(!detail::validity::is_self_described_cbor_tag(Number),
                  "the tag wrapper takes no tag 55799; it has no semantics (RFC 8949 3.4.6), and structs reads "
                  "through it.");
    static constexpr std::uint64_t number = Number;
    T content;
};

namespace detail
{

template <class T>
consteval std::size_t no_fixed_size()
{
    std::unreachable();
}

}

template <class Root>
consteval bool tags_registered();

template <class T>
class schema;

template <class T>
class static_dictionary;

template <class E>
class typed_array_view;

template <class S>
struct fixed_element {};

namespace detail
{

template <class U>
inline constexpr bool is_std_variant = false;

template <class... A>
inline constexpr bool is_std_variant<std::variant<A...>> = true;

struct directory {
    std::size_t at;
    std::size_t count;
    std::size_t end;
};

template <class Value, class Context, auto Element>
class indexing_iterator
{
    std::shared_ptr<void const> owner;
    std::string_view encoded;
    std::span<char const> list;
    std::size_t position = 0;
    std::uint64_t length = 0;
    CBOR_NO_UNIQUE_ADDRESS Context context{};

    indexing_iterator(std::shared_ptr<void const> o, std::string_view const b, std::span<char const> const l, std::size_t const p,
                      std::uint64_t const n, Context const c)
        : owner(std::move(o)), encoded(b), list(l), position(p), length(n), context(c)
    {
    }

    Value read_element(std::size_t const at) const
    {
        auto element = [&] {
            if constexpr (std::same_as<Context, std::monostate>)
                return Element(list, length, at);
            else
                return Element(owner, encoded, list, length, at, context);
        }();
        detail::validity::throw_logic_error_if(!element.has_value(),
                                               "cbor::schema: the iterator is outside of its list");
        return *std::move(element);
    }

    template <class>
    friend class cbor::schema;

    template <class>
    friend class cbor::typed_array_view;

public:
    using iterator_concept = std::random_access_iterator_tag;
    using iterator_category = std::input_iterator_tag;
    using value_type = Value;
    using difference_type = std::ptrdiff_t;

    indexing_iterator() = default;

    Value operator*() const
    {
        return read_element(position);
    }

    Value operator[](difference_type const n) const
    {
        return read_element(position + static_cast<std::size_t>(n));
    }

    indexing_iterator &operator++()
    {
        ++position;
        return *this;
    }

    indexing_iterator operator++(int)
    {
        indexing_iterator const was = *this;
        ++position;
        return was;
    }

    indexing_iterator &operator--()
    {
        --position;
        return *this;
    }

    indexing_iterator operator--(int)
    {
        indexing_iterator const was = *this;
        --position;
        return was;
    }

    indexing_iterator &operator+=(difference_type const n)
    {
        position += static_cast<std::size_t>(n);
        return *this;
    }

    indexing_iterator &operator-=(difference_type const n)
    {
        position -= static_cast<std::size_t>(n);
        return *this;
    }

    friend indexing_iterator operator+(indexing_iterator i, difference_type const n)
    {
        return i += n;
    }

    friend indexing_iterator operator+(difference_type const n, indexing_iterator i)
    {
        return i += n;
    }

    friend indexing_iterator operator-(indexing_iterator i, difference_type const n)
    {
        return i -= n;
    }

    friend difference_type operator-(indexing_iterator const &a, indexing_iterator const &b)
    {
        return static_cast<difference_type>(a.position - b.position);
    }

    friend bool operator==(indexing_iterator const &a, indexing_iterator const &b)
    {
        return a.position == b.position;
    }

    friend std::strong_ordering operator<=>(indexing_iterator const &a, indexing_iterator const &b)
    {
        return a.position <=> b.position;
    }
};

}

namespace detail
{

enum class description_place { inside, apart };

class reflection
{
    static constexpr std::size_t item_head = detail::heads::initial_byte_size + sizeof(std::uint32_t);
    static constexpr std::size_t dynamic_type_sizes = detail::heads::initial_byte_size + item_head;
    static constexpr std::size_t shared_first = 16;

    template <class T>
    struct fixed_length {};

    template <class E, std::size_t N>
    struct fixed_length<E[N]> {
        using element = std::remove_cv_t<E>;
        static constexpr std::size_t value = N;
    };

    template <class E, std::size_t N>
    struct fixed_length<std::array<E, N>> {
        using element = std::remove_cv_t<E>;
        static constexpr std::size_t value = N;
    };

    template <class E, std::size_t N>
        requires(N != std::dynamic_extent)
    struct fixed_length<std::span<E, N>> {
        using element = std::remove_cv_t<E>;
        static constexpr std::size_t value = N;
    };

    template <class U>
    static constexpr bool is_text_range = requires {
        requires std::ranges::contiguous_range<U>;
        requires std::same_as<std::remove_cv_t<std::ranges::range_value_t<U>>, char> ||
                     std::same_as<std::remove_cv_t<std::ranges::range_value_t<U>>, char8_t>;
    };

    template <class U>
    static constexpr bool is_byte_range = requires {
        requires std::ranges::contiguous_range<U>;
        requires std::same_as<std::remove_cv_t<std::ranges::range_value_t<U>>, unsigned char> ||
                     std::same_as<std::remove_cv_t<std::ranges::range_value_t<U>>, std::byte>;
    };

    template <class U>
    static constexpr bool is_fixed_string = requires {
        typename fixed_length<U>::element;
        requires std::same_as<typename fixed_length<U>::element, char> ||
                     std::same_as<typename fixed_length<U>::element, char8_t> ||
                     std::same_as<typename fixed_length<U>::element, unsigned char> ||
                     std::same_as<typename fixed_length<U>::element, std::byte>;
    };

    template <class U>
    static constexpr bool has_fixed_underlying_type = std::is_enum_v<U> && requires { U{0}; };

    template <class U>
    static constexpr bool is_optional = requires(U const &v) {
        v.has_value();
        *v;
        typename U::value_type;
    } && !requires { typename U::error_type; };

    template <class U>
    static constexpr bool is_inline_optional = is_optional<U> && requires {
        requires has_describe_members<typename U::value_type>;
        requires !requires { fixed_length<typename U::value_type>::value; };
    };

    template <class U>
    static constexpr bool is_map = std::ranges::sized_range<U> && requires {
        typename U::key_type;
        typename U::mapped_type;
    };

    template <class U>
    static constexpr bool is_list = std::ranges::sized_range<U> && !is_text_range<U> && !is_byte_range<U> && !is_optional<U> &&
                                    !is_map<U> && !requires { fixed_length<U>::value; };

    template <class E>
    static consteval std::uint64_t typed_array_tag()
    {
        constexpr std::uint64_t f = std::is_floating_point_v<E> ? 1 : 0;
        constexpr std::uint64_t s = std::is_signed_v<E> && !std::is_floating_point_v<E> ? 1 : 0;
        constexpr std::uint64_t e = sizeof(E) > 1 ? 1 : 0;
        constexpr std::uint64_t ll = static_cast<std::uint64_t>(std::countr_zero(sizeof(E))) - f;
        return std::to_underlying(rfc8746::tag_number::typed_array_first) | f << std::to_underlying(rfc8746::bit_field::f) |
               s << std::to_underlying(rfc8746::bit_field::s) | e << std::to_underlying(rfc8746::bit_field::e) |
               ll << std::to_underlying(rfc8746::bit_field::ll);
    }

    template <class E>
    static constexpr bool is_typed_array_integer = requires {
        requires std::integral<E> && !std::same_as<E, bool> && !std::same_as<E, char> && !std::same_as<E, wchar_t> &&
                     !std::same_as<E, char8_t> && !std::same_as<E, char16_t> && !std::same_as<E, char32_t>;
        requires sizeof(E) <= sizeof(std::uint64_t);
    };

    template <class E>
    static constexpr bool is_typed_array_float = requires {
        requires std::is_floating_point_v<E> && std::numeric_limits<E>::is_iec559;
        requires(sizeof(E) == sizeof(std::uint16_t) && std::numeric_limits<E>::digits == detail::ieee754::half_precision.significand_bits + 1) ||
                    (sizeof(E) == sizeof(float) && std::numeric_limits<E>::digits == std::numeric_limits<float>::digits) ||
                    (sizeof(E) == sizeof(double) &&
                     std::numeric_limits<E>::digits == std::numeric_limits<double>::digits);
    };

    template <class E>
    static constexpr bool is_typed_array_element = is_typed_array_integer<E> || is_typed_array_float<E>;

    template <class U>
    static constexpr bool is_typed_array = requires {
        requires is_list<U>;
        requires is_typed_array_element<std::remove_cv_t<std::ranges::range_value_t<U>>>;
    };

    template <class U>
#ifdef CBOR_HAS_INT128
    static constexpr bool is_wide_integer = std::same_as<U, int128> || std::same_as<U, uint128>;
#else
    static constexpr bool is_wide_integer = false;
#endif

    template <class U>
    static constexpr bool is_struct = has_describe_members<U> || (std::is_class_v<U> && std::is_aggregate_v<U>);

    template <class U, class... A>
    static consteval bool contains(std::tuple<std::type_identity<A>...>)
    {
        return (std::is_same_v<U, A> || ...);
    }

    template <class U, class... A>
    static consteval std::size_t index_in(std::tuple<std::type_identity<A>...>)
    {
        std::array<bool, sizeof...(A) + 1> const hits{std::is_same_v<U, A>..., true};
        return static_cast<std::size_t>(std::ranges::find(hits, true) - hits.begin());
    }

    template <auto Build>
    static constexpr auto static_bytes = [] {
        std::array<char, Build().size()> bytes{};
        std::ranges::copy(Build(), bytes.begin());
        return bytes;
    }();

    template <class E>
    CBOR_ALWAYS_INLINE static E read_typed_array_element(std::span<char const, sizeof(E)> const in)
    {
        std::array<char, sizeof(E)> little;
        std::ranges::copy(in, little.begin());
        if constexpr (std::endian::native == std::endian::big)
            std::ranges::reverse(little);
        return std::bit_cast<E>(little);
    }

    template <class E>
    CBOR_ALWAYS_INLINE static void write_typed_array_element(std::span<char, sizeof(E)> const out,
                                                             E const value)
    {
        auto little = std::bit_cast<std::array<char, sizeof(E)>>(value);
        if constexpr (std::endian::native == std::endian::big)
            std::ranges::reverse(little);
        std::ranges::copy(little, out.begin());
    }

    static consteval bool tag_taken_by_standard_type(std::uint64_t const tag)
    {
        return tag == std::to_underlying(rfc8949::tag_number::standard_date_time_string) ||
               tag == std::to_underlying(rfc8949::tag_number::epoch_based_date_time) ||
               tag == std::to_underlying(rfc8949::tag_number::unsigned_bignum) ||
               tag == std::to_underlying(rfc8949::tag_number::negative_bignum) ||
               tag == std::to_underlying(rfc8949::tag_number::encoded_cbor_data_item) ||
               tag == std::to_underlying(rfc8943::tag_number::days_since_epoch_date) ||
               tag == std::to_underlying(rfc8943::tag_number::full_date_string) ||
               tag == std::to_underlying(cbor_sets::tag_number::set) ||
               (tag >= std::to_underlying(rfc8746::tag_number::typed_array_first) &&
                tag <= std::to_underlying(rfc8746::tag_number::typed_array_last)) ||
               tag == std::to_underlying(detail::validity::tag_number::fixed_array);
    }

    static consteval bool tag_invalid(std::uint64_t const tag)
    {
        return tag == std::numeric_limits<std::uint16_t>::max() || tag == std::numeric_limits<std::uint32_t>::max() ||
               tag == std::numeric_limits<std::uint64_t>::max() ||
               tag == std::to_underlying(notable_tags::tag_number::programming_aid_for_simple_values);
    }

    template <class Root>
    static consteval bool descriptions_valid()
    {
        constexpr auto check = []<class U>(std::type_identity<U>) {
            static_assert(has_describe_members<U>,
                          "cbor::schema takes each struct through cbor::describe_members<T>.");
            if constexpr (has_describe_members<U>) {
                static_assert(description_valid<U>());
                static_assert(base_described<U>(),
                              "cbor::schema takes a class with a base class only through "
                              "CBOR_DEFINE_DERIVED_TYPE_MEMBERS or describe_members<T>::base, which names its one "
                              "direct base class.");
                if constexpr (tag_declared<U>())
                    static_assert(describe_members<U>::tag.has_value(),
                                  "cbor::schema takes a struct with a tag; cbor::untagged is for cbor::structs.");
                static_assert(std::apply([](auto const &...m) { return ((m.key.major == major_type::text_string) && ...); },
                                         describe_members<U>::members),
                              "cbor::schema takes a text key in cbor::describe_members; an integer key is for "
                              "cbor::structs.");
                static_assert(decode_form_valid<U>(),
                              "cbor::schema decodes a class through its default constructor, or through a "
                              "constructor that takes the described members in the order of the description, each "
                              "of a type with a default constructor.");
                static_assert(variant_members_valid<U>());
            }
        };
        if constexpr (is_struct<std::remove_cv_t<Root>>)
            std::apply([&](auto... type) { (check(type), ...); }, packing_table_of<Root>{});
        static_assert(tags_registered<Root>(), "cbor::schema takes one tag for one struct only.");
        return true;
    }

    template <class U>
    static consteval bool base_described()
    {
        if constexpr (has_described_base<U>) {
            using B = typename describe_members<U>::base;
            if constexpr (!std::is_class_v<B> || std::is_same_v<B, U> || !std::is_base_of_v<B, U>) {
                return false;
            } else {
#ifdef __cpp_impl_reflection
                constexpr auto bases =
                    std::define_static_array(std::meta::bases_of(^^U, std::meta::access_context::unprivileged()));
                return bases.size() == 1 && std::meta::dealias(std::meta::type_of(bases[0])) == std::meta::dealias(^^B);
#else
                return true;
#endif
            }
        } else {
#ifdef __cpp_impl_reflection
            return std::meta::bases_of(^^U, std::meta::access_context::unprivileged()).empty();
#else
            return true;
#endif
        }
    }

    template <class M>
    static consteval bool holds_variant()
    {
        using U = std::remove_cv_t<M>;
        if constexpr (detail::is_std_variant<U>)
            return true;
        else if constexpr (requires { fixed_length<U>::value; })
            return holds_variant<typename fixed_length<U>::element>();
        else if constexpr (is_struct<U>)
            return false;
        else if constexpr (is_optional<U>)
            return holds_variant<typename U::value_type>();
        else if constexpr (is_map<U>)
            return holds_variant<typename U::key_type>() || holds_variant<typename U::mapped_type>();
        else if constexpr (std::ranges::sized_range<U>)
            return holds_variant<std::ranges::range_value_t<U>>();
        else
            return false;
    }

    template <class A, class First>
    static consteval bool base_shared()
    {
        if constexpr (has_described_base<A> && has_described_base<First>)
            return std::is_same_v<typename describe_members<A>::base, typename describe_members<First>::base>;
        else
            return false;
    }

    template <class A>
    static constexpr bool is_string_alternative =
        (is_text_range<A> || is_byte_range<A>) && !requires { fixed_length<A>::value; };

    template <class A>
    static constexpr bool is_value_alternative = std::is_arithmetic_v<A> || has_fixed_underlying_type<A> || is_wide_integer<A>;

    template <class A>
    static constexpr bool is_alternative =
        has_describe_members<A> || is_string_alternative<A> || is_value_alternative<A>;

    static constexpr std::size_t item_prefix_capacity = detail::heads::head_size(std::numeric_limits<std::uint64_t>::max());

    static constexpr std::size_t item_prefixes_capacity = 2;

    struct item_heads {
        std::size_t size;
        std::size_t count;
        std::array<std::array<char, item_prefix_capacity>, item_prefixes_capacity> prefixes;
    };

    template <class A>
    static consteval item_heads item_heads_of()
    {
        using U = std::remove_cv_t<A>;
        if constexpr (has_fixed_underlying_type<U>) {
            return item_heads_of<std::underlying_type_t<U>>();
        } else {
            std::vector<char> first;
            std::vector<char> second;
            if constexpr (has_describe_members<U>) {
                detail::heads::append_head(first, major_type::tag, *tag_number_of<U>());
            } else if constexpr (is_string_alternative<U>) {
                first.push_back(detail::heads::initial_byte(is_text_range<U> ? major_type::text_string : major_type::byte_string,
                                                    std::to_underlying(rfc8949::additional_information::four_byte_argument)));
            } else {
                std::span<char const> const zero = zero_initialized<void, U>();
                std::size_t n = 1;
                if constexpr (is_wide_integer<U>)
                    n = detail::heads::head_size(std::to_underlying(rfc8949::tag_number::unsigned_bignum)) + detail::heads::head_size(sizeof(U));
                else if constexpr (std::is_floating_point_v<U>)
                    n = fixed_size<U, void>() - sizeof(decltype(float_bits(U{})));
                auto const zeros = zero.first(n);
                first = std::vector<char>(zeros.begin(), zeros.end());
                if constexpr (std::same_as<U, bool>
#ifdef CBOR_HAS_INT128
                              || std::same_as<U, int128>
#endif
                ) {
                    second = first;
                    second.front() = static_cast<char>(static_cast<unsigned char>(first.front()) | 1u);
                } else if constexpr (std::signed_integral<U>) {
                    second = first;
                    second.front() = static_cast<char>(static_cast<unsigned char>(first.front()) |
                                                       1u << rfc8949::additional_information_bits);
                }
            }
            item_heads h{first.size(), second.empty() ? 1uz : 2uz, {}};
            std::ranges::copy(first, h.prefixes[0].begin());
            std::ranges::copy(second, h.prefixes[1].begin());
            return h;
        }
    }

    static consteval bool item_heads_overlap(item_heads const a, item_heads const b)
    {
        std::size_t const n = std::min(a.size, b.size);
        for (std::size_t i = 0; i < a.count; ++i)
            for (std::size_t j = 0; j < b.count; ++j)
                if (std::ranges::equal(std::span(a.prefixes[i]).first(n), std::span(b.prefixes[j]).first(n)))
                    return true;
        return false;
    }

    template <class V>
    static consteval bool alternative_heads_distinct()
    {
        return []<std::size_t... K>(std::index_sequence<K...>) {
            std::array<item_heads, sizeof...(K)> const all{item_heads_of<std::variant_alternative_t<K, V>>()...};
            for (std::size_t i = 0; i < all.size(); ++i)
                for (std::size_t j = i + 1; j < all.size(); ++j)
                    if (item_heads_overlap(all[i], all[j]))
                        return false;
            return true;
        }(std::make_index_sequence<std::variant_size_v<V>>{});
    }

    template <class V>
    static consteval std::size_t first_class_alternative()
    {
        return []<std::size_t... K>(std::index_sequence<K...>) {
            std::array<bool, sizeof...(K) + 1> const hits{has_describe_members<std::remove_cv_t<std::variant_alternative_t<K, V>>>..., true};
            return static_cast<std::size_t>(std::ranges::find(hits, true) - hits.begin());
        }(std::make_index_sequence<std::variant_size_v<V>>{});
    }

    template <class V>
    static consteval bool class_bases_shared()
    {
        constexpr std::size_t f = first_class_alternative<V>();
        if constexpr (f == std::variant_size_v<V>) {
            return true;
        } else {
            using F = std::variant_alternative_t<f, V>;
            constexpr std::size_t classes = []<std::size_t... K>(std::index_sequence<K...>) {
                return (std::size_t{has_describe_members<std::remove_cv_t<std::variant_alternative_t<K, V>>>} + ... + 0);
            }(std::make_index_sequence<std::variant_size_v<V>>{});
            if constexpr (classes <= 1)
                return true;
            else
                return []<std::size_t... K>(std::index_sequence<K...>) {
                    return ((!has_describe_members<std::remove_cv_t<std::variant_alternative_t<K, V>>> ||
                             base_shared<std::variant_alternative_t<K, V>, F>()) &&
                            ...);
                }(std::make_index_sequence<std::variant_size_v<V>>{});
        }
    }

    template <class M>
    static consteval bool variant_member_valid()
    {
        using U = std::remove_cv_t<M>;
        if constexpr (detail::is_std_variant<U>) {
            [[maybe_unused]] constexpr auto alternatives = []<std::size_t... K>(std::index_sequence<K...>) {
                return std::tuple<std::type_identity<std::variant_alternative_t<K, U>>...>{};
            }(std::make_index_sequence<std::variant_size_v<U>>{});
            constexpr bool monostate_absent = !contains<std::monostate>(decltype(alternatives){});
            static_assert(monostate_absent, "cbor::schema takes no std::monostate in a std::variant.");
            constexpr bool enums_fixed = []<std::size_t... K>(std::index_sequence<K...>) {
                return ((!std::is_enum_v<std::remove_cv_t<std::variant_alternative_t<K, U>>> ||
                         has_fixed_underlying_type<std::remove_cv_t<std::variant_alternative_t<K, U>>>) &&
                        ...);
            }(std::make_index_sequence<std::variant_size_v<U>>{});
            static_assert(enums_fixed, "cbor::schema takes an enum in a std::variant only with a fixed underlying type.");
            constexpr bool described = []<std::size_t... K>(std::index_sequence<K...>) {
                return (is_alternative<std::remove_cv_t<std::variant_alternative_t<K, U>>> && ...);
            }(std::make_index_sequence<std::variant_size_v<U>>{});
            static_assert(!monostate_absent || !enums_fixed || described,
                          "cbor::schema takes as an alternative of a std::variant a class with cbor::describe_members, a "
                          "number, bool, an enum, a text or a byte string; a list, a map, an optional, an array or a "
                          "variant is not taken.");
            constexpr bool unique = []<std::size_t... K>(std::index_sequence<K...>) {
                return ((index_in<std::variant_alternative_t<K, U>>(decltype(alternatives){}) == K) && ...);
            }(std::make_index_sequence<std::variant_size_v<U>>{});
            static_assert(unique, "cbor::schema takes each alternative of a std::variant once.");
            if constexpr (monostate_absent && enums_fixed && described && unique) {
                static_assert(class_bases_shared<U>(),
                              "cbor::schema takes a std::variant of classes that name one and the same direct base "
                              "class through CBOR_DEFINE_DERIVED_TYPE_MEMBERS or describe_members<T>::base.");
                static_assert(alternative_heads_distinct<U>(),
                              "cbor::schema takes no two alternatives of a std::variant whose items begin with the same "
                              "CBOR head.");
            }
        } else {
            static_assert(!holds_variant<U>(),
                          "cbor::schema takes a std::variant as a member of a described class only; a list, a map, an "
                          "array or a std::optional of a std::variant is not taken.");
        }
        return true;
    }

    template <class U>
    static consteval bool variant_members_valid()
    {
        return []<std::size_t... I>(std::index_sequence<I...>) {
            return (variant_member_valid<describe::member_t<U, I>>() && ...);
        }(std::make_index_sequence<describe::members_count<U>>{});
    }

    template <class U>
    static consteval bool tag_declared()
    {
        return requires {
            { describe_members<U>::tag } -> std::same_as<std::optional<cbor::tag> const &>;
        };
    }

    template <class U>
    static consteval std::optional<std::uint64_t> tag_number_of()
    {
        if constexpr (has_describe_members<U> || has_describe_value<U>) {
            if constexpr (tag_declared<U>())
                if (describe_members<U>::tag.has_value())
                    return describe_members<U>::tag->number;
        }
        return std::nullopt;
    }

    template <class M, class B>
    static std::type_identity<B> class_of(M B::*);

    template <class U, class P>
    static consteval bool member_of()
    {
        using C = typename decltype(class_of(P{}))::type;
        return std::is_base_of_v<C, U> && requires(U &u, P p) { u.*p; };
    }

    template <class U>
    static consteval bool members_of_class()
    {
        return std::apply([](auto const &...m) { return (member_of<U, decltype(m.pointer)>() && ...); },
                          describe_members<U>::members);
    }

    template <class U>
    static consteval bool describes_array()
    {
        if constexpr (has_describe_members<U>)
            return []<std::size_t... I>(std::index_sequence<I...>) {
                return (std::is_array_v<describe::member_t<U, I>> || ...);
            }(std::make_index_sequence<describe::members_count<U>>{});
        else
            return false;
    }

    template <class U>
    static consteval bool decode_form_valid()
    {
        if constexpr (std::is_default_constructible_v<U>)
            return true;
        else if constexpr (std::is_aggregate_v<U>)
            return false;
        else
            return []<std::size_t... I>(std::index_sequence<I...>) {
                return (std::is_default_constructible_v<describe::member_t<U, I>> && ...) &&
                       std::is_constructible_v<U, describe::member_t<U, I>...>;
            }(std::make_index_sequence<describe::members_count<U>>{});
    }

    template <class U, std::size_t... I>
    static std::type_identity<std::tuple<describe::member_t<U, I>...>> arguments_type(std::index_sequence<I...>);

    template <class U>
    using arguments_of = typename decltype(arguments_type<U>(std::make_index_sequence<describe::members_count<U>>{}))::type;

    template <class U>
    static constexpr arguments_of<U> make_arguments()
    {
        return arguments_of<U>{};
    }

    template <class U, class Container>
    static constexpr arguments_of<U> make_arguments(Container const &container)
    {
        if constexpr (requires { container.get_allocator(); })
            return arguments_of<U>(std::allocator_arg, container.get_allocator());
        else
            return arguments_of<U>{};
    }

    template <class U, class P>
    static consteval bool converts_to_member_of()
    {
        return requires(typename decltype(class_of(P{}))::type *b) { static_cast<U *>(b); };
    }

    template <class U, std::size_t J, std::size_t L>
    static consteval bool pointers_differ()
    {
        constexpr auto a = std::get<J>(describe_members<U>::members).pointer;
        constexpr auto b = std::get<L>(describe_members<U>::members).pointer;
        using PA = std::remove_cvref_t<decltype(a)>;
        using PB = std::remove_cvref_t<decltype(b)>;
        using MA = std::remove_reference_t<decltype(std::declval<U &>().*a)>;
        using MB = std::remove_reference_t<decltype(std::declval<U &>().*b)>;
        if constexpr (J == L || !std::is_same_v<MA, MB>)
            return true;
        else if constexpr (converts_to_member_of<U, PA>() && converts_to_member_of<U, PB>())
            return static_cast<MA U::*>(a) != static_cast<MB U::*>(b);
        else if constexpr (std::is_same_v<PA, PB>)
            return a != b;
        else
            return true;
    }

    template <class U, std::size_t J, std::size_t... L>
    static consteval bool pointer_differs_from_all(std::index_sequence<L...>)
    {
        return (pointers_differ<U, J, L>() && ...);
    }

    template <class U>
    static consteval bool pointers_unique()
    {
        constexpr std::size_t n = std::tuple_size_v<std::remove_cvref_t<decltype(describe_members<U>::members)>>;
        return []<std::size_t... J>(std::index_sequence<J...>) {
            return (pointer_differs_from_all<U, J>(std::make_index_sequence<n>{}) && ...);
        }(std::make_index_sequence<n>{});
    }

    static consteval auto key_encoding_of(map_key const key)
    {
        return std::tuple(detail::heads::initial_byte(key.major, detail::heads::preferred_argument_info(key.argument)),
                          key.argument, key.text);
    }

    static consteval bool key_encoding_less(map_key const a, map_key const b)
    {
        return key_encoding_of(a) < key_encoding_of(b);
    }

    template <class... P>
    static consteval bool keys_unique(std::tuple<member<P>...> const &members)
    {
        std::vector<map_key> keys;
        std::apply([&](auto const &...m) { (keys.push_back(m.key), ...); }, members);
        std::ranges::sort(keys, key_encoding_less);
        return std::ranges::adjacent_find(keys, {}, key_encoding_of) == std::ranges::end(keys);
    }

    template <std::size_t N>
    static consteval std::array<std::size_t, N> keys_sorted(std::array<map_key, N> const &keys)
    {
        std::array<std::size_t, N> order;
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::ranges::sort(order, [&](std::size_t const a, std::size_t const b) { return key_encoding_less(keys[a], keys[b]); });
        return order;
    }

    template <class U>
    static constexpr std::array<std::size_t, describe::members_count<U>> key_order =
        keys_sorted([]<std::size_t... I>(std::index_sequence<I...>) {
            return std::array<map_key, sizeof...(I)>{describe::key_of<U, I>...};
        }(std::make_index_sequence<describe::members_count<U>>{}));

    template <class U, class F>
    CBOR_ALWAYS_INLINE static constexpr void for_each_field(F &&f)
    {
        [&]<std::size_t... K>(std::index_sequence<K...>) {
            (f(std::integral_constant<std::size_t, key_order<U>[K]>{}), ...);
        }(std::make_index_sequence<describe::members_count<U>>{});
    }

    template <class U, class P>
    static consteval std::size_t member_index_of(P const pointer)
    {
        std::size_t found = describe::members_count<U>;
        for_each_field<U>([&](auto i) {
            constexpr auto listed = std::get<decltype(i)::value>(describe_members<U>::members).pointer;
            if constexpr (std::is_same_v<std::remove_cv_t<decltype(listed)>, P>)
                if (listed == pointer)
                    found = decltype(i)::value;
        });
        return found;
    }

    template <class T>
    static consteval bool annotations_absent()
    {
#ifdef __cpp_impl_reflection
        std::meta::info const type = std::meta::dealias(^^T);
        if (annotated(type, ^^cbor::tag))
            return false;
#endif
        return true;
    }

    template <class U>
    static consteval bool tag_valid()
    {
        static_assert(tag_declared<U>(), "cbor::describe_members<T>::tag is a std::optional<cbor::tag>.");
        if constexpr (tag_declared<U>()) {
            static_assert(!describe_members<U>::tag.has_value() ||
                              !tag_taken_by_standard_type(describe_members<U>::tag->number),
                          "cbor::describe_members takes a tag that no standard type has.");
            static_assert(!describe_members<U>::tag.has_value() || !tag_invalid(describe_members<U>::tag->number),
                          "cbor::describe_members takes a tag that the IANA registry calls always invalid.");
            static_assert(
                !describe_members<U>::tag.has_value() ||
                    !detail::validity::tag_refused_by_value_types(describe_members<U>::tag->number),
                "cbor::describe_members takes no tag 28 and no tag 29; structs and schema read no value "
                "under them.");
            static_assert(
                !describe_members<U>::tag.has_value() ||
                    !detail::validity::is_self_described_cbor_tag(describe_members<U>::tag->number),
                "cbor::describe_members takes no tag 55799; it has no semantics (RFC 8949 3.4.6), and structs "
                "reads through it.");
        }
        return true;
    }

    template <class U>
    static consteval bool description_valid()
    {
        static_assert(tag_valid<U>());
        static_assert(members_of_class<U>(), "cbor::describe_members lists a member of another class.");
        if constexpr (members_of_class<U>()) {
            static_assert(pointers_unique<U>(), "cbor::describe_members lists a member twice.");
            static_assert(reflected_members_listed<U>(),
                          "cbor::describe_members lists other members than the type has: reflection with "
                          "unprivileged() reads them, or a structured binding counts them.");
        }
        static_assert(keys_unique(describe_members<U>::members), "cbor::describe_members gives two members the same key.");
        static_assert(annotations_absent<U>(),
                      "a type with cbor::describe_members takes its members, keys and tag from the description only.");
        return true;
    }

#ifdef __cpp_impl_reflection
    static consteval void add_public_members(std::meta::info const type, std::vector<std::meta::info> &out)
    {
        for (std::meta::info const b : std::meta::bases_of(type, std::meta::access_context::unprivileged()))
            add_public_members(std::meta::type_of(b), out);
        for (std::meta::info const m :
             std::meta::nonstatic_data_members_of(type, std::meta::access_context::unprivileged()))
            out.push_back(m);
    }

    template <class U>
    static consteval std::span<std::meta::info const> public_members()
    {
        std::vector<std::meta::info> out;
        add_public_members(std::meta::dealias(^^U), out);
        return std::define_static_array(out);
    }

    template <class U, std::meta::info R>
    static consteval bool listed_once()
    {
        return std::apply(
            [](auto const &...m) {
                auto const hit = [](auto const &e) {
                    if constexpr (std::is_same_v<decltype(e.pointer), decltype(&[:R:])>)
                        return e.pointer == &[:R:];
                    else
                        return false;
                };
                return (int{hit(m)} + ... + 0) == 1;
            },
            describe_members<U>::members);
    }
#endif

    template <class U>
    static consteval bool reflected_members_listed()
    {
#ifdef __cpp_impl_reflection
        static constexpr auto r = public_members<U>();
        constexpr std::size_t n = std::tuple_size_v<std::remove_cvref_t<decltype(describe_members<U>::members)>>;
        if constexpr (r.size() != n)
            return false;
        else
            return []<std::size_t... I>(std::index_sequence<I...>) {
                return (listed_once<U, r[I]>() && ...);
            }(std::make_index_sequence<r.size()>{});
#elif defined(__has_builtin)
#if __has_builtin(__builtin_structured_binding_size)
        if constexpr (requires { __builtin_structured_binding_size(U); })
            return !std::is_aggregate_v<U> || has_described_base<U> ||
                   __builtin_structured_binding_size(U) == describe::members_count<U>;
        else
            return true;
#else
        return true;
#endif
#else
        return true;
#endif
    }

#ifdef __cpp_impl_reflection
    static consteval std::string_view key_of(std::meta::info const r)
    {
        auto const name = std::meta::u8identifier_of(r);
        return std::define_static_string(std::string(name.begin(), name.end()));
    }

    static consteval bool annotated(std::meta::info const entity, std::meta::info const type)
    {
        return std::ranges::any_of(std::meta::annotations_of(entity), [type](std::meta::info const a) {
            return std::meta::remove_const(std::meta::type_of(a)) == type;
        });
    }

    template <class E, class Alloc>
    static consteval bool uses_allocator_aggregate()
    {
        if constexpr (std::uses_allocator_v<E, Alloc> || !std::is_class_v<E> || !std::is_aggregate_v<E>) {
            return false;
        } else {
            if (!std::meta::bases_of(^^E, std::meta::access_context::unprivileged()).empty())
                return false;
            bool reached = false;
            template for (constexpr std::meta::info m :
                          std::define_static_array(std::meta::nonstatic_data_members_of(^^E, std::meta::access_context::unprivileged()))) {
                using M = typename[:std::meta::type_of(m):];
                if constexpr (std::is_array_v<M> || std::is_reference_v<M>)
                    return false;
                else
                    reached = reached || std::uses_allocator_v<M, Alloc> || uses_allocator_aggregate<M, Alloc>();
            }
            return reached;
        }
    }

    template <class E, class Alloc>
    static constexpr E make_element(Alloc const &alloc, E &&from)
    {
        if constexpr (uses_allocator_aggregate<E, Alloc>()) {
            static constexpr auto members =
                std::define_static_array(std::meta::nonstatic_data_members_of(^^E, std::meta::access_context::unprivileged()));
            return [&]<std::size_t... I>(std::index_sequence<I...>) {
                return E{make_element<typename[:std::meta::type_of(members[I]):]>(alloc, std::move(from.[:members[I]:]))...};
            }(std::make_index_sequence<members.size()>());
        } else {
            return std::make_obj_using_allocator<E>(alloc, std::move(from));
        }
    }

    template <class U>
    static consteval std::span<std::meta::info const> data_members()
    {
        std::vector<std::meta::info> members(std::from_range, std::meta::nonstatic_data_members_of(
                                                                  std::meta::dealias(^^U), std::meta::access_context::unprivileged()));
        std::ranges::sort(members, {}, [](std::meta::info const m) { return key_encoding_of(map_key(key_of(m))); });
        return std::define_static_array(members);
    }

    template <class U, std::meta::info M>
    static consteval std::size_t member_index_of()
    {
        return member_index_of<U>(&[:M:]);
    }
#elif defined(BOOST_PFR_ENABLED) && BOOST_PFR_ENABLED
    template <class E, class Alloc>
    static consteval bool uses_allocator_aggregate()
    {
        if constexpr (std::uses_allocator_v<E, Alloc> || !std::is_class_v<E> || !std::is_aggregate_v<E> ||
                      std::ranges::range<E> || has_described_base<E>) {
            return false;
        } else if constexpr (describes_array<E>()) {
            return false;
        } else {
            return []<std::size_t... I>(std::index_sequence<I...>) {
                return ((!std::is_array_v<boost::pfr::tuple_element_t<I, E>> &&
                         !std::is_reference_v<boost::pfr::tuple_element_t<I, E>>) &&
                        ...) &&
                       (false || ... ||
                        (std::uses_allocator_v<boost::pfr::tuple_element_t<I, E>, Alloc> ||
                         uses_allocator_aggregate<boost::pfr::tuple_element_t<I, E>, Alloc>()));
            }(std::make_index_sequence<boost::pfr::tuple_size_v<E>>());
        }
    }

    template <class E, class Alloc>
    static constexpr E make_element(Alloc const &alloc, E &&from)
    {
        if constexpr (uses_allocator_aggregate<E, Alloc>()) {
            return [&]<std::size_t... I>(std::index_sequence<I...>) {
                return E{make_element<boost::pfr::tuple_element_t<I, E>>(alloc, std::move(boost::pfr::get<I>(from)))...};
            }(std::make_index_sequence<boost::pfr::tuple_size_v<E>>());
        } else {
            return std::make_obj_using_allocator<E>(alloc, std::move(from));
        }
    }
#else
    template <class E, class Alloc>
    static consteval bool uses_allocator_aggregate()
    {
        return false;
    }

    template <class E, class Alloc>
    static constexpr E make_element(Alloc const &alloc, E &&from)
    {
        return std::make_obj_using_allocator<E>(alloc, std::move(from));
    }
#endif

    template <class E, class Container>
    static constexpr E make_element(Container const &container)
    {
        if constexpr (requires { container.get_allocator(); }) {
            if constexpr (uses_allocator_aggregate<E, decltype(container.get_allocator())>())
                return make_element<E>(container.get_allocator(), E{});
            else
                return std::make_obj_using_allocator<E>(container.get_allocator());
        } else {
            return E{};
        }
    }

    template <class M>
    static consteval auto fixed_leaf_of()
    {
        if constexpr (std::same_as<M, bool>)
            return std::type_identity<std::uint8_t>{};
        else if constexpr (has_fixed_underlying_type<M>)
            return std::type_identity<std::underlying_type_t<M>>{};
        else
            return std::type_identity<M>{};
    }

    template <class M>
    using fixed_leaf_t = typename decltype(fixed_leaf_of<M>())::type;

    template <class M>
    static constexpr bool is_fixed_leaf = is_typed_array_element<fixed_leaf_t<M>>;

    template <class M>
    static consteval bool fixed_member_valid()
    {
        if constexpr (is_fixed_leaf<M>) {
            return true;
        } else if constexpr (requires { fixed_length<M>::value; }) {
            if constexpr (is_fixed_string<M>)
                return false;
            else
                return fixed_length<M>::value > 0 && is_fixed_leaf<std::remove_cv_t<typename fixed_length<M>::element>>;
        } else {
            return fixed_struct_valid<M>();
        }
    }

    template <class S>
    static consteval bool fixed_struct_valid()
    {
        if constexpr (!has_describe_members<S> || !std::is_default_constructible_v<S> || requires { fixed_length<S>::value; }) {
            return false;
        } else {
            bool valid = describe::members_count<S> > 0;
            for_each_field<S>([&](auto i) { valid = valid && fixed_member_valid<describe::member_t<S, decltype(i)::value>>(); });
            return valid;
        }
    }

    template <class U>
    static constexpr bool is_fixed_vector = requires {
        requires is_list<U> && !is_typed_array<U>;
        requires fixed_struct_valid<std::remove_cv_t<std::ranges::range_value_t<U>>>();
    };

    template <class U>
    static constexpr bool is_record_list = requires {
        requires is_list<U> && !is_typed_array<U> && !is_fixed_vector<U>;
        requires is_struct<std::remove_cv_t<std::ranges::range_value_t<U>>> &&
                     !is_list<std::remove_cv_t<std::ranges::range_value_t<U>>> &&
                     !is_map<std::remove_cv_t<std::ranges::range_value_t<U>>> &&
                     !is_optional<std::remove_cv_t<std::ranges::range_value_t<U>>>;
    };

    template <class M>
    static consteval std::size_t fixed_width()
    {
        if constexpr (is_fixed_leaf<M>) {
            return sizeof(fixed_leaf_t<M>);
        } else if constexpr (requires { fixed_length<M>::value; }) {
            return fixed_length<M>::value * sizeof(fixed_leaf_t<std::remove_cv_t<typename fixed_length<M>::element>>);
        } else {
            std::size_t width = 0;
            for_each_field<M>([&](auto i) { width += fixed_width<describe::member_t<M, decltype(i)::value>>(); });
            return width;
        }
    }

    template <class S, std::size_t Member>
    static consteval std::size_t fixed_offset()
    {
        std::size_t at = 0;
        bool before = true;
        for_each_field<S>([&](auto i) {
            before = before && decltype(i)::value != Member;
            if (before)
                at += fixed_width<describe::member_t<S, decltype(i)::value>>();
        });
        return at;
    }

    template <class S>
    static consteval bool fixed_layout_native()
    {
        if constexpr (std::endian::native != std::endian::little || !std::is_trivially_copyable_v<S> ||
                      sizeof(S) != fixed_width<S>()) {
            return false;
        } else {
            bool same = true;
            for_each_field<S>([&](auto i) {
                constexpr std::size_t I = decltype(i)::value;
                using M = std::remove_cv_t<describe::member_t<S, I>>;
                if constexpr (!std::is_trivially_copyable_v<M> || sizeof(M) != fixed_width<M>()) {
                    same = false;
                } else {
                    constexpr std::size_t at = fixed_offset<S, I>();
                    std::array<std::byte, sizeof(S)> bytes{};
                    std::ranges::fill(std::span(bytes).subspan(at, sizeof(M)), std::byte{1});
                    auto const probe = std::bit_cast<S>(bytes);
                    auto const read = std::bit_cast<std::array<std::byte, sizeof(M)>>(describe::get<I>(probe));
                    same = same && std::ranges::all_of(read, [](std::byte const b) { return b == std::byte{1}; });
                    if constexpr (fixed_struct_valid<M>())
                        same = same && fixed_layout_native<M>();
                }
            });
            return same;
        }
    }

    static constexpr std::size_t description_elements = 2;

    static constexpr std::size_t description_field_elements = 2;

    static constexpr std::size_t counted_description_field_elements = 3;

    static constexpr std::size_t fixed_array_elements = 2;

    static constexpr std::size_t inline_optional_elements = 2;

    static constexpr std::size_t table_count_at = [] consteval {
        std::vector<char> encoded;
        detail::heads::append_head(encoded, major_type::tag, std::to_underlying(packed_cbor::tag_number::basic_packed_cbor));
        detail::heads::append_head(encoded, major_type::array, packed_cbor::tag_content_elements);
        return encoded.size() + detail::heads::initial_byte_size;
    }();

    static constexpr std::size_t table_count_end = table_count_at + sizeof(std::uint32_t);

    template <class S>
    static consteval void encode_description(std::vector<char> &encoded)
    {
        detail::heads::append_head(encoded, major_type::array, description_elements);
        detail::heads::append_head(encoded, major_type::unsigned_integer, *tag_number_of<S>());
        detail::heads::append_head(encoded, major_type::array, describe::members_count<S>);
        for_each_field<S>([&](auto i) {
            using M = describe::member_t<S, decltype(i)::value>;
            constexpr std::string_view key = describe::key_of<S, decltype(i)::value>.text;
            constexpr bool counted = !is_fixed_leaf<M> && requires { fixed_length<M>::value; };
            detail::heads::append_head(encoded, major_type::array,
                               counted ? counted_description_field_elements : description_field_elements);
            detail::heads::append_head(encoded, major_type::text_string, key.size());
            encoded.insert(encoded.end(), key.begin(), key.end());
            if constexpr (is_fixed_leaf<M>) {
                detail::heads::append_head(encoded, major_type::unsigned_integer, typed_array_tag<fixed_leaf_t<M>>());
            } else if constexpr (counted) {
                using L = fixed_leaf_t<std::remove_cv_t<typename fixed_length<M>::element>>;
                detail::heads::append_head(encoded, major_type::unsigned_integer, typed_array_tag<L>());
                detail::heads::append_head(encoded, major_type::unsigned_integer, fixed_length<M>::value);
            } else {
                encode_description<M>(encoded);
            }
        });
    }

    template <class U, std::size_t K, class Lists>
    static consteval auto collect_description_members(Lists const lists)
    {
        if constexpr (K == describe::members_count<U>)
            return lists;
        else
            return collect_description_members<U, K + 1>(
                collect_description_types<describe::member_t<U, key_order<U>[K]>>(lists));
    }

    template <class V, std::size_t K, class Lists>
    static consteval auto collect_description_alternatives(Lists const lists)
    {
        if constexpr (K == std::variant_size_v<V>)
            return lists;
        else
            return collect_description_alternatives<V, K + 1>(collect_description_types<std::variant_alternative_t<K, V>>(lists));
    }

    template <class T, class Visited, class Types>
    static consteval auto collect_description_types(std::pair<Visited, Types> const lists)
    {
        using U = std::remove_cv_t<T>;
        if constexpr (detail::is_std_variant<U>) {
            return collect_description_alternatives<U, 0>(lists);
        } else if constexpr (requires { fixed_length<U>::value; }) {
            return collect_description_types<typename fixed_length<U>::element>(lists);
        } else if constexpr (has_describe_members<U>) {
            if constexpr (contains<U>(Visited{}))
                return lists;
            else
                return collect_description_members<U, 0>(
                    std::pair(std::tuple_cat(lists.first, std::tuple<std::type_identity<U>>{}), lists.second));
        } else if constexpr (is_inline_optional<U> || is_optional<U>) {
            return collect_description_types<typename U::value_type>(lists);
        } else if constexpr (is_map<U>) {
            return collect_description_types<typename U::mapped_type>(collect_description_types<typename U::key_type>(lists));
        } else if constexpr (is_fixed_vector<U>) {
            using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
            if constexpr (contains<E>(Types{}))
                return lists;
            else
                return std::pair(lists.first, std::tuple_cat(lists.second, std::tuple<std::type_identity<E>>{}));
        } else if constexpr (std::ranges::sized_range<U>) {
            return collect_description_types<std::ranges::range_value_t<U>>(lists);
        } else {
            return lists;
        }
    }

    template <class Root>
    using description_types_of = decltype(collect_description_types<Root>(std::pair<std::tuple<>, std::tuple<>>{}).second);

    template <class Root>
    friend consteval bool cbor::tags_registered();

    template <class T, class Root>
    static consteval std::size_t fixed_size();

    template <class T, std::size_t Member, class Root>
    static consteval std::size_t member_offset();

    template <class E>
    static constexpr bool is_byte_like = std::same_as<E, char> || std::same_as<E, char8_t> ||
                                         std::same_as<E, unsigned char> || std::same_as<E, std::byte>;

    template <class T>
    static consteval std::size_t reference_count()
    {
        using U = std::remove_cv_t<T>;
        if constexpr (std::is_arithmetic_v<U> || std::is_enum_v<U> || is_wide_integer<U>) {
            return 0;
        } else if constexpr (requires { fixed_length<U>::value; }) {
            using E = typename fixed_length<U>::element;
            if constexpr (is_byte_like<E>)
                return 0;
            else
                return fixed_length<U>::value * reference_count<E>();
        } else if constexpr (detail::is_std_variant<U>) {
            return 1;
        } else if constexpr (has_describe_members<U>) {
            std::size_t count = 0;
            for_each_field<U>([&](auto i) { count += reference_count<describe::member_t<U, decltype(i)::value>>(); });
            return count;
        } else if constexpr (is_inline_optional<U>) {
            return reference_count<typename U::value_type>();
        } else {
            return 1;
        }
    }

    template <class U, std::size_t Member>
    static consteval std::size_t reference_offset()
    {
        std::size_t count = 0;
        bool before = true;
        for_each_field<U>([&](auto i) {
            before = before && decltype(i)::value != Member;
            if (before)
                count += reference_count<describe::member_t<U, decltype(i)::value>>();
        });
        return count;
    }

    template <class T, class Root>
    static consteval std::size_t first_reference_offset()
    {
        using U = std::remove_cv_t<T>;
        if constexpr (requires { fixed_length<U>::value; }) {
            return detail::heads::head_size(fixed_length<U>::value) + first_reference_offset<typename fixed_length<U>::element, Root>();
        } else if constexpr (has_describe_members<U>) {
            std::size_t found = 0;
            bool seen = false;
            for_each_field<U>([&](auto i) {
                constexpr std::size_t I = decltype(i)::value;
                using M = describe::member_t<U, I>;
                if constexpr (reference_count<M>() != 0) {
                    if (!seen)
                        found = member_offset<U, I, Root>() + first_reference_offset<M, Root>();
                    seen = true;
                }
            });
            return found;
        } else if constexpr (is_inline_optional<U>) {
            return inline_optional_head + first_reference_offset<typename U::value_type, Root>();
        } else {
            return 0;
        }
    }

    static constexpr std::size_t inline_optional_head = 2;

    static constexpr std::size_t typed_array_head = detail::heads::initial_byte_size + sizeof(std::uint8_t) + item_head;

    static constexpr void encode_fixed_width_head(std::vector<char> &encoded, major_type const major, std::size_t const width)
    {
        detail::heads::append_head(
            encoded, major,
            static_cast<std::uint8_t>(std::to_underlying(rfc8949::additional_information::one_byte_argument) +
                                      std::countr_zero(width)),
            0);
    }

    template <class Root, class T>
    static consteval void encode_zero_initialized(std::vector<char> &encoded)
    {
        using U = std::remove_cv_t<T>;
        if constexpr (std::same_as<U, bool>) {
            detail::heads::append_head(encoded, major_type::simple, std::to_underlying(simple_value::false_value));
        } else if constexpr (std::is_enum_v<U>) {
            encode_zero_initialized<Root, std::underlying_type_t<U>>(encoded);
#ifdef CBOR_HAS_INT128
        } else if constexpr (std::same_as<U, int128> || std::same_as<U, uint128>) {
            detail::heads::append_head(encoded, major_type::tag,
                               std::to_underlying(rfc8949::tag_number::unsigned_bignum));
            detail::heads::append_head(encoded, major_type::byte_string, sizeof(U));
            encoded.resize(encoded.size() + sizeof(U));
#endif
        } else if constexpr (std::is_integral_v<U>) {
            encode_fixed_width_head(encoded, major_type::unsigned_integer, sizeof(U));
        } else if constexpr (std::is_floating_point_v<U>) {
            constexpr int digits = std::numeric_limits<U>::digits;
#if defined(__STDCPP_FLOAT16_T__)
            if constexpr (digits == std::numeric_limits<std::float16_t>::digits)
                encode_fixed_width_head(encoded, major_type::simple, sizeof(std::float16_t));
            else
#endif
            if constexpr (
#if defined(__STDCPP_BFLOAT16_T__)
                digits == std::numeric_limits<std::bfloat16_t>::digits ||
#endif
                digits == std::numeric_limits<float>::digits)
                encode_fixed_width_head(encoded, major_type::simple, sizeof(float));
            else if constexpr (digits == std::numeric_limits<double>::digits)
                encode_fixed_width_head(encoded, major_type::simple, sizeof(double));
            else {
                detail::heads::append_head(encoded, major_type::tag,
                                   std::to_underlying(rfc8746::tag_number::float128_big_endian));
                detail::heads::append_head(encoded, major_type::byte_string, sizeof(decltype(float_bits(U{}))));
                encoded.resize(encoded.size() + sizeof(decltype(float_bits(U{}))));
            }
        } else if constexpr (requires { fixed_length<U>::value; }) {
            using E = typename fixed_length<U>::element;
            constexpr std::size_t n = fixed_length<U>::value;
            if constexpr (std::same_as<E, char> || std::same_as<E, char8_t>) {
                detail::heads::append_head(encoded, major_type::text_string, n);
                encoded.resize(encoded.size() + n);
            } else if constexpr (std::same_as<E, unsigned char> || std::same_as<E, std::byte>) {
                detail::heads::append_head(encoded, major_type::byte_string, n);
                encoded.resize(encoded.size() + n);
            } else {
                detail::heads::append_head(encoded, major_type::array, n);
                for (std::size_t i = 0; i < n; ++i)
                    encode_zero_initialized<Root, E>(encoded);
            }
        } else if constexpr (has_describe_members<U>) {
            detail::heads::append_head(encoded, major_type::tag, *tag_number_of<U>());
            encode_straight_reference<Root, U>(encoded);
            encode_fixed_width_head(encoded, major_type::array, sizeof(std::uint32_t));
            auto const count = detail::heads::big_endian(static_cast<std::uint32_t>(describe::members_count<U>));
            std::ranges::copy(count, std::span(encoded).template last<sizeof(std::uint32_t)>().begin());
            for_each_field<U>([&](auto i) { encode_zero_initialized<Root, describe::member_t<U, decltype(i)::value>>(encoded); });
        } else if constexpr (is_inline_optional<U>) {
            constexpr std::size_t size = fixed_size<typename U::value_type, Root>();
            static_assert(size >= item_head, "The bytes of an absent struct must hold the head of a byte string.");
            detail::heads::append_head(encoded, major_type::array, inline_optional_elements);
            detail::heads::append_head(encoded, major_type::simple, std::to_underlying(simple_value::false_value));
            encoded.push_back(detail::heads::initial_byte(major_type::byte_string,
                                                          std::to_underlying(rfc8949::additional_information::four_byte_argument)));
            auto const length = detail::heads::big_endian(static_cast<std::uint32_t>(size - item_head));
            encoded.insert(encoded.end(), length.begin(), length.end());
            encoded.resize(encoded.size() + size - item_head);
        } else {
            detail::heads::append_head(encoded, major_type::tag, std::to_underlying(packed_cbor::tag_number::reference));
            encode_fixed_width_head(encoded, major_type::unsigned_integer, sizeof(std::uint32_t));
        }
    }

    template <class Root, class T>
    static consteval std::span<char const> zero_initialized()
    {
        return static_bytes<[]() consteval {
            std::vector<char> encoded;
            encode_zero_initialized<Root, T>(encoded);
            return encoded;
        }>;
    }

    template <class U>
    static consteval std::span<char const> record_keys()
    {
        return static_bytes<[]() consteval {
            std::vector<char> encoded;
            detail::heads::append_head(encoded, major_type::tag, std::to_underlying(packed_cbor::tag_number::record_function));
            detail::heads::append_head(encoded, major_type::array, describe::members_count<U>);
            for_each_field<U>([&](auto i) {
                constexpr std::string_view key = describe::key_of<U, decltype(i)::value>.text;
                detail::heads::append_head(encoded, major_type::text_string, key.size());
                encoded.insert(encoded.end(), key.begin(), key.end());
            });
            return encoded;
        }>;
    }

    template <class U, std::size_t K, class Types>
    static consteval auto collect_record_members(Types const types)
    {
        if constexpr (K == describe::members_count<U>)
            return types;
        else
            return collect_record_members<U, K + 1>(collect_record_types<describe::member_t<U, key_order<U>[K]>>(types));
    }

    template <class V, std::size_t K, class Types>
    static consteval auto collect_record_alternatives(Types const types)
    {
        if constexpr (K == std::variant_size_v<V>)
            return types;
        else
            return collect_record_alternatives<V, K + 1>(collect_record_types<std::variant_alternative_t<K, V>>(types));
    }

    template <class T, class Types>
    static consteval auto collect_record_types(Types const types)
    {
        using U = std::remove_cv_t<T>;
        if constexpr (detail::is_std_variant<U>) {
            return collect_record_alternatives<U, 0>(types);
        } else if constexpr (requires { fixed_length<U>::value; }) {
            return collect_record_types<typename fixed_length<U>::element>(types);
        } else if constexpr (is_struct<U>) {
            if constexpr (contains<U>(Types{}))
                return types;
            else if constexpr (has_describe_members<U>)
                return collect_record_members<U, 0>(std::tuple_cat(types, std::tuple<std::type_identity<U>>{}));
            else
                return std::tuple_cat(types, std::tuple<std::type_identity<U>>{});
        } else if constexpr (is_inline_optional<U> || is_optional<U>) {
            return collect_record_types<typename U::value_type>(types);
        } else if constexpr (is_map<U>) {
            return collect_record_types<typename U::mapped_type>(collect_record_types<typename U::key_type>(types));
        } else if constexpr (std::ranges::sized_range<U>) {
            return collect_record_types<std::ranges::range_value_t<U>>(types);
        } else {
            return types;
        }
    }

    template <class Root>
    using packing_table_of = decltype(collect_record_types<Root>(std::tuple<>{}));

    template <class Root>
    static constexpr std::size_t description_entries_of =
        std::tuple_size_v<packing_table_of<Root>> + std::tuple_size_v<description_types_of<Root>>;

    template <class Root>
    static consteval std::size_t root_index_of()
    {
        return std::max(shared_first, description_entries_of<Root>);
    }

    template <class Root>
    static consteval std::size_t fillers_of()
    {
        return root_index_of<Root>() - description_entries_of<Root>;
    }

    template <class Root>
    static consteval std::size_t first_item_index_of()
    {
        return root_index_of<Root>() + 2;
    }

    static consteval void append_table_reference(std::vector<char> &encoded, std::size_t const index)
    {
        if (index < shared_first) {
            detail::heads::append_head(encoded, major_type::simple, index);
        } else {
            std::size_t const m = index - shared_first;
            detail::heads::append_head(encoded, major_type::tag, std::to_underlying(packed_cbor::tag_number::reference));
            detail::heads::append_head(encoded, static_cast<major_type>(m & 1), m >> 1);
        }
    }

    template <class Root>
    static consteval std::span<char const> rump_of()
    {
        return static_bytes<[]() consteval {
            std::vector<char> encoded;
            append_table_reference(encoded, root_index_of<Root>());
            return encoded;
        }>;
    }

    template <class Root, class S>
    static consteval std::span<char const> fixed_array_head()
    {
        return static_bytes<[]() consteval {
            std::vector<char> encoded;
            detail::heads::append_head(encoded, major_type::tag,
                               std::to_underlying(detail::validity::tag_number::fixed_array));
            detail::heads::append_head(encoded, major_type::array, fixed_array_elements);
            append_table_reference(encoded, std::tuple_size_v<packing_table_of<Root>> + index_in<S>(description_types_of<Root>{}));
            encoded.push_back(detail::heads::initial_byte(major_type::byte_string,
                                                  std::to_underlying(rfc8949::additional_information::four_byte_argument)));
            return encoded;
        }>;
    }

    static constexpr std::uint64_t straight_argument_count =
        std::to_underlying(packed_cbor::tag_number::straight_argument_last) -
        std::to_underlying(packed_cbor::tag_number::straight_argument_first) + 1;

    template <class Root, class U>
    static consteval std::uint64_t argument_index_of()
    {
        return index_in<std::remove_cv_t<U>>(packing_table_of<Root>{});
    }

    template <class Root, class U>
    static consteval void encode_straight_reference(std::vector<char> &encoded)
    {
        constexpr std::uint64_t i = argument_index_of<Root, U>();
        if constexpr (i < straight_argument_count) {
            detail::heads::append_head(encoded, major_type::tag,
                               std::to_underlying(packed_cbor::tag_number::straight_argument_first) + i);
        } else {
            detail::heads::append_head(encoded, major_type::tag, std::to_underlying(packed_cbor::tag_number::reference));
            detail::heads::append_head(encoded, major_type::array, packed_cbor::tag_content_elements);
            detail::heads::append_head(encoded, major_type::unsigned_integer, i - straight_argument_count);
        }
    }

    template <class Root, class U>
    static consteval std::size_t straight_reference_size()
    {
        std::vector<char> encoded;
        encode_straight_reference<Root, U>(encoded);
        return encoded.size();
    }

    template <class Root>
    static consteval std::span<char const> description_of()
    {
        return static_bytes<[]() consteval {
            std::vector<char> encoded;
            std::apply(
                [&]<class... U>(std::type_identity<U>...) {
                    (encoded.insert(encoded.end(), record_keys<U>().begin(), record_keys<U>().end()), ...);
                },
                packing_table_of<Root>{});
            std::apply([&]<class... U>(std::type_identity<U>...) { (encode_description<U>(encoded), ...); },
                       description_types_of<Root>{});
            return encoded;
        }>;
    }

    template <class Root, description_place D>
    static consteval std::span<char const> packing_prefix_of()
    {
        return static_bytes<[]() consteval {
            std::vector<char> encoded;
            detail::heads::append_head(encoded, major_type::tag, std::to_underlying(packed_cbor::tag_number::basic_packed_cbor));
            detail::heads::append_head(encoded, major_type::array, packed_cbor::tag_content_elements);
            encode_fixed_width_head(encoded, major_type::array, sizeof(std::uint32_t));
            if constexpr (D == description_place::inside) {
                constexpr auto description = description_of<Root>();
                encoded.insert(encoded.end(), description.begin(), description.end());
            }
            encoded.insert(encoded.end(), fillers_of<Root>(),
                           detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::undefined)));
            return encoded;
        }>;
    }

    template <class Root, description_place D>
    static consteval std::size_t table_first_of()
    {
        if constexpr (D == description_place::inside)
            return first_item_index_of<Root>();
        else
            return first_item_index_of<Root>() - description_entries_of<Root>;
    }

    template <class Root, description_place D>
    static consteval std::size_t root_at()
    {
        return packing_prefix_of<Root, D>().size();
    }

    template <class Root, description_place D>
    static consteval std::size_t directory_head_at()
    {
        return root_at<Root, D>() + fixed_size<Root, Root>();
    }

    template <class Root, description_place D>
    static consteval std::size_t directory_at()
    {
        return directory_head_at<Root, D>() + item_head;
    }

    template <class Root, description_place D>
    static consteval std::size_t item_entries_at()
    {
        return directory_at<Root, D>() + sizeof(std::uint32_t);
    }

    template <class Root, description_place D>
    static consteval std::size_t least_size_of()
    {
        constexpr auto least = detail::validity::checked_mul(reference_count<Root>() + 1, sizeof(std::uint32_t))
                                   .and_then([](std::size_t const entries) {
                                       return detail::validity::checked_add(directory_at<Root, D>(), entries);
                                   })
                                   .and_then([](std::size_t const items) {
                                       return detail::validity::checked_add(items, rump_of<Root>().size());
                                   });
        static_assert(least.has_value(), "The least size of a message must fit in std::size_t.");
        return *least;
    }

    template <class U>
    static constexpr auto float_bits(U const value)
    {
        constexpr int digits = std::numeric_limits<U>::digits;
#if defined(__STDCPP_FLOAT16_T__)
        if constexpr (digits == std::numeric_limits<std::float16_t>::digits)
            return std::bit_cast<std::uint16_t>(value);
        else
#endif
#if defined(__STDCPP_BFLOAT16_T__)
        if constexpr (digits == std::numeric_limits<std::bfloat16_t>::digits)
            return std::uint32_t{std::bit_cast<std::uint16_t>(value)} << std::numeric_limits<std::uint16_t>::digits;
        else
#endif
        if constexpr (digits == std::numeric_limits<float>::digits)
            return std::bit_cast<std::uint32_t>(value);
        else if constexpr (digits == std::numeric_limits<double>::digits)
            return std::bit_cast<std::uint64_t>(value);
#if defined(CBOR_HAS_INT128) && defined(__STDCPP_FLOAT128_T__)
        else
            return std::bit_cast<uint128>(static_cast<std::float128_t>(value));
#endif
    }

    template <class Root>
    struct second_item {
        std::size_t items = 0;
        std::size_t bytes = 0;
        bool overflow = false;
        bool too_deep = false;

        void enter()
        {
            too_deep |= !detail::validity::check_recursion_limit();
        }

        void add_bytes(std::size_t const n)
        {
            auto const sum = detail::validity::checked_add(bytes, n);
            overflow |= !sum;
            bytes = sum.value_or(bytes);
        }

        void add_block(std::size_t const count, std::size_t const size)
        {
            auto const block = detail::validity::checked_mul(count, size);
            overflow |= !block;
            add_bytes(block.value_or(0));
        }

        template <class E, class R>
        void add_elements(R const &range)
        {
            if constexpr (fixed_struct_valid<std::remove_cv_t<E>>()) {
                items += 1;
                add_bytes(fixed_array_head<Root, std::remove_cv_t<E>>().size() + sizeof(std::uint32_t));
                add_block(std::ranges::size(range), fixed_width<std::remove_cv_t<E>>());
                return;
            } else if constexpr (is_typed_array_element<std::remove_cv_t<E>>) {
                items += 1;
                add_bytes(typed_array_head);
                add_block(std::ranges::size(range), sizeof(E));
                return;
            }
            items += 1;
            add_bytes(item_head);
            add_block(std::ranges::size(range), fixed_size<E, Root>());
            if constexpr (!std::is_arithmetic_v<E> && !std::is_enum_v<E>)
                for (auto const &e : range)
                    add<E>(e);
        }

        template <class T>
        void add(T const &value)
        {
            using U = std::remove_cv_t<T>;
            if constexpr (std::is_arithmetic_v<U> || std::is_enum_v<U> || is_wide_integer<U>) {
            } else if constexpr (requires { fixed_length<U>::value; }) {
                using E = typename fixed_length<U>::element;
                if constexpr (!std::is_arithmetic_v<E> && !std::same_as<E, std::byte>)
                    for (auto const &e : value)
                        add<E>(e);
            } else if constexpr (has_describe_members<U>) {
                for_each_field<U>([&] CBOR_ALWAYS_INLINE(auto i) {
                    add<describe::member_t<U, decltype(i)::value>>(describe::get<decltype(i)::value>(value));
                });
            } else if constexpr (detail::is_std_variant<U>) {
                detail::validity::throw_logic_error_if(
                    value.valueless_by_exception(), "cbor::schema::encode: the std::variant holds no value");
                items += 1;
                enter();
                if (too_deep) [[unlikely]]
                    return;
                std::visit(
                    [&]<class A>(A const &held) {
                        if constexpr (is_string_alternative<A>) {
                            add_bytes(item_head + std::ranges::size(held));
                        } else {
                            add_bytes(fixed_size<A, Root>());
                            if constexpr (has_describe_members<A>)
                                add<A>(held);
                        }
                    },
                    value);
            } else if constexpr (is_inline_optional<U>) {
                using E = typename U::value_type;
                if (value.has_value()) {
                    add<E>(*value);
                } else {
                    items += reference_count<E>();
                    add_bytes(reference_count<E>());
                }
            } else if constexpr (is_optional<U>) {
                items += 1;
                add_bytes(item_head);
                if (value.has_value()) {
                    add_bytes(fixed_size<typename U::value_type, Root>());
                    add<typename U::value_type>(*value);
                }
            } else if constexpr (is_text_range<U> || is_byte_range<U>) {
                items += 1;
                add_bytes(item_head + std::ranges::size(value));
            } else if constexpr (is_map<U>) {
                items += 1;
                add_bytes(item_head);
                add_block(std::ranges::size(value),
                          fixed_size<typename U::key_type, Root>() + fixed_size<typename U::mapped_type, Root>());
                for (auto const &[k, v] : value) {
                    add<typename U::key_type>(k);
                    add<typename U::mapped_type>(v);
                }
            } else {
                add_elements<std::ranges::range_value_t<U>>(value);
            }
        }
    };

    template <class Root, class E>
    CBOR_ALWAYS_INLINE static void copy_zero_initialized(std::span<char, fixed_size<E, Root>()> const field)
    {
        constexpr std::size_t n = fixed_size<E, Root>();
        static_assert(zero_initialized<Root, E>().size() >= n, "The zero-initialized encoding must hold the whole field.");
        std::span<char const, n> const from = zero_initialized<Root, E>().template first<n>();
        std::copy(from.begin(), from.end(), field.begin());
    }

    struct encode_cursor {
        std::size_t position;
        std::size_t index;
        std::size_t depth = 0;
    };

    template <class Root, class E, bool Exact, description_place D, class R>
    CBOR_ALWAYS_INLINE static encode_cursor encode_elements(std::span<char> const out, std::size_t const data, R const &range,
                                       encode_cursor position)
    {
        constexpr std::size_t size = fixed_size<E, Root>();
        std::size_t at = data;
        for (auto const &e : range) {
            position = encode_record<Root, E, Exact, D>(out, out.subspan(at).template first<size>(), e, position);
            at += size;
        }
        return position;
    }

    template <class S>
    CBOR_ALWAYS_INLINE static std::size_t write_string(std::span<char> const out, std::size_t const item, S const &value)
    {
        std::size_t const data = item + item_head;
        std::size_t const length = std::ranges::size(value);
        detail::heads::write_item_head(out, item, is_text_range<S> ? major_type::text_string : major_type::byte_string, length);
        auto const from = std::as_bytes(std::span(value));
        std::copy(from.begin(), from.end(), std::as_writable_bytes(out.subspan(data, length)).begin());
        return data + length;
    }

    template <class Root, bool Exact, description_place D, class V>
    CBOR_ALWAYS_INLINE static encode_cursor encode_reference(std::span<char> const out, std::span<char, dynamic_type_sizes> const field,
                                        V const &value, encode_cursor c)
    {
        using U = std::remove_cv_t<V>;
        std::size_t const j = c.index++;
        std::size_t const item = c.position;
        std::size_t const m = j + first_item_index_of<Root>() - shared_first;
        detail::heads::write_u32(out, item_entries_at<Root, D>() + sizeof(std::uint32_t) * j, item);
        field[1] =
            detail::heads::initial_byte(static_cast<major_type>(m & 1),
                                std::to_underlying(rfc8949::additional_information::four_byte_argument));
        auto const n = detail::heads::big_endian(static_cast<std::uint32_t>(m >> 1));
        std::ranges::copy(n, field.template last<sizeof(std::uint32_t)>().begin());
        std::size_t const data = item + item_head;
        if constexpr (detail::is_std_variant<U>) {
            std::visit(
                [&]<class A>(A const &held) {
                    if constexpr (is_string_alternative<A>)
                        c.position = write_string(out, item, held);
                    else
                        c.position = item + fixed_size<A, Root>();
                },
                value);
        } else if constexpr (is_optional<U>) {
            using E = typename U::value_type;
            detail::heads::write_item_head(out, item, major_type::array, value.has_value() ? 1 : 0);
            c.position = data + (value.has_value() ? fixed_size<E, Root>() : 0);
        } else if constexpr (is_text_range<U> || is_byte_range<U>) {
            c.position = write_string(out, item, value);
        } else if constexpr (is_map<U>) {
            using K = typename U::key_type;
            using M = typename U::mapped_type;
            std::size_t const length = std::ranges::size(value);
            detail::heads::write_item_head(out, item, major_type::map, length);
            c.position = data + length * (fixed_size<K, Root>() + fixed_size<M, Root>());
        } else if constexpr (is_typed_array<U>) {
            using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
            std::size_t const length = std::ranges::size(value);
            out[item] = detail::heads::initial_byte(
                major_type::tag, std::to_underlying(rfc8949::additional_information::one_byte_argument));
            out[item + detail::heads::initial_byte_size] = static_cast<char>(typed_array_tag<E>());
            detail::heads::write_item_head(out, item + detail::heads::initial_byte_size + sizeof(std::uint8_t), major_type::byte_string,
                                   length * sizeof(E));
            std::size_t const elements = item + typed_array_head;
            c.position = elements + length * sizeof(E);
            if constexpr (std::endian::native == std::endian::little && std::ranges::contiguous_range<U>) {
                auto const from = std::as_bytes(std::span(value));
                std::ranges::copy(from, std::as_writable_bytes(out.subspan(elements, from.size())).begin());
            } else {
                std::size_t at = elements;
                for (E const e : value) {
                    write_typed_array_element<E>(out.subspan(at).template first<sizeof(E)>(), e);
                    at += sizeof(E);
                }
            }
        } else if constexpr (is_fixed_vector<U>) {
            using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
            static constexpr auto head = fixed_array_head<Root, E>();
            constexpr std::size_t width = fixed_width<E>();
            std::size_t const length = std::ranges::size(value);
            std::ranges::copy(head, out.subspan(item).template first<head.size()>().begin());
            detail::heads::write_u32(out, item + head.size(), length * width);
            std::size_t at = item + head.size() + sizeof(std::uint32_t);
            c.position = at + length * width;
            if constexpr (fixed_layout_native<E>() && std::ranges::contiguous_range<U>) {
                auto const from = std::as_bytes(std::span(value));
                std::ranges::copy(from, std::as_writable_bytes(out.subspan(at, from.size())).begin());
            } else {
                for (auto const &e : value) {
                    write_fixed_struct<E>(out.subspan(at).template first<width>(), e);
                    at += width;
                }
            }
        } else {
            using E = std::ranges::range_value_t<U>;
            std::size_t const length = std::ranges::size(value);
            detail::heads::write_item_head(out, item, major_type::array, length);
            c.position = data + length * fixed_size<E, Root>();
        }
        return c;
    }

    template <class Root, bool Exact, description_place D, class V>
    CBOR_ALWAYS_INLINE static encode_cursor encode_reference_records(std::span<char> const out,
                                                                    std::span<char, dynamic_type_sizes> const field,
                                                                    V const &value, encode_cursor c)
    {
        using U = std::remove_cv_t<V>;
        constexpr bool holds_records = detail::is_std_variant<U> || is_optional<U> ||
                                       (!is_text_range<U> && !is_byte_range<U> && !is_typed_array<U> && !is_fixed_vector<U>);
        if constexpr (holds_records) {
            std::size_t const j = *read_shared_index<Root, false>(field);
            std::size_t const item = detail::heads::read_unsigned<std::uint32_t>(
                out.subspan(item_entries_at<Root, D>() + sizeof(std::uint32_t) * j).template first<sizeof(std::uint32_t)>());
            std::size_t const data = item + item_head;
            if constexpr (detail::is_std_variant<U>) {
                std::visit(
                    [&]<class A>(A const &held) {
                        if constexpr (!is_string_alternative<A>) {
                            c.depth += 1;
                            if (!detail::validity::check_recursion_limit()) [[unlikely]]
                                return;
                            c = encode_record<Root, A, Exact, D>(out, out.subspan(item).template first<fixed_size<A, Root>()>(), held, c);
                            c.depth -= 1;
                        }
                    },
                    value);
            } else if constexpr (is_optional<U>) {
                using E = typename U::value_type;
                if (value.has_value())
                    c = encode_record<Root, E, Exact, D>(out, out.subspan(data).template first<fixed_size<E, Root>()>(), *value, c);
            } else if constexpr (is_map<U>) {
                using K = typename U::key_type;
                using M = typename U::mapped_type;
                std::size_t at = data;
                for (auto const &[k, v] : value) {
                    c = encode_record<Root, K, Exact, D>(out, out.subspan(at).template first<fixed_size<K, Root>()>(), k, c);
                    at += fixed_size<K, Root>();
                    c = encode_record<Root, M, Exact, D>(out, out.subspan(at).template first<fixed_size<M, Root>()>(), v, c);
                    at += fixed_size<M, Root>();
                }
            } else {
                c = encode_elements<Root, std::ranges::range_value_t<U>, Exact, D>(out, data, value, c);
            }
        }
        return c;
    }

    template <class Root, class T, bool Exact, description_place D>
    CBOR_ALWAYS_INLINE static encode_cursor encode_records(std::span<char> const out, std::span<char, fixed_size<T, Root>()> const field,
                                                          T const &value, encode_cursor c)
    {
        using U = std::remove_cv_t<T>;
        if constexpr (reference_count<U>() == 0) {
            return c;
        } else if constexpr (requires { fixed_length<U>::value; }) {
            using E = typename fixed_length<U>::element;
            std::size_t at = detail::heads::head_size(fixed_length<U>::value);
            for (auto const &e : value) {
                c = encode_records<Root, E, Exact, D>(out, field.subspan(at).template first<fixed_size<E, Root>()>(), e, c);
                at += fixed_size<E, Root>();
            }
            return c;
        } else if constexpr (has_describe_members<U>) {
            for_each_field<U>([&] CBOR_ALWAYS_INLINE(auto i) {
                constexpr std::size_t I = decltype(i)::value;
                using M = describe::member_t<U, I>;
                c = encode_records<Root, M, Exact, D>(
                    out, field.template subspan<member_offset<U, I, Root>(), fixed_size<M, Root>()>(), describe::get<I>(value), c);
            });
            return c;
        } else if constexpr (is_inline_optional<U>) {
            using E = typename U::value_type;
            auto const inner = field.template subspan<inline_optional_head, fixed_size<E, Root>()>();
            if (value.has_value())
                return encode_records<Root, E, Exact, D>(out, inner, *value, c);
            return c;
        } else {
            return encode_reference_records<Root, Exact, D>(out, field, value, c);
        }
    }

    template <class Root, class T, bool Exact, description_place D>
    CBOR_ALWAYS_INLINE static encode_cursor encode_record(std::span<char> const out, std::span<char, fixed_size<T, Root>()> const field,
                                                         T const &value, encode_cursor c)
    {
        copy_zero_initialized<Root, T>(field);
        c = encode_value<Root, T, Exact, D>(out, field, value, c);
        return encode_records<Root, T, Exact, D>(out, field, value, c);
    }

    template <class S>
    CBOR_ALWAYS_INLINE static void write_fixed_struct(std::span<char, fixed_width<S>()> const out, S const &value)
    {
        for_each_field<S>([&] CBOR_ALWAYS_INLINE(auto i) {
            constexpr std::size_t I = decltype(i)::value;
            using M = describe::member_t<S, I>;
            constexpr std::size_t at = fixed_offset<S, I>();
            if constexpr (is_fixed_leaf<M>) {
                using L = fixed_leaf_t<M>;
                write_typed_array_element<L>(out.template subspan<at, sizeof(L)>(), static_cast<L>(describe::get<I>(value)));
            } else if constexpr (requires { fixed_length<M>::value; }) {
                using L = fixed_leaf_t<std::remove_cv_t<typename fixed_length<M>::element>>;
                for (std::size_t k = 0; k < fixed_length<M>::value; ++k)
                    write_typed_array_element<L>(out.subspan(at + k * sizeof(L)).template first<sizeof(L)>(),
                                                 static_cast<L>(describe::get<I>(value)[k]));
            } else {
                write_fixed_struct<M>(out.template subspan<at, fixed_width<M>()>(), describe::get<I>(value));
            }
        });
    }

    template <class Root, class T, bool Exact, description_place D>
    CBOR_ALWAYS_INLINE static encode_cursor encode_value(std::span<char> const out, std::span<char, fixed_size<T, Root>()> const field,
                                    T const &value, encode_cursor position)
    {
        using U = std::remove_cv_t<T>;
        if constexpr (std::same_as<U, bool>) {
            field.front() = detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::false_value) + value);
        } else if constexpr (std::is_enum_v<U>) {
            position = encode_value<Root, std::underlying_type_t<U>, Exact, D>(out, field, std::to_underlying(value), position);
#ifdef CBOR_HAS_INT128
        } else if constexpr (std::same_as<U, int128> || std::same_as<U, uint128>) {
            uint128 magnitude = static_cast<uint128>(value);
            if constexpr (std::same_as<U, int128>) {
                uint128 const sign = static_cast<uint128>(value >> std::numeric_limits<int128>::digits);
                field.front() = detail::heads::initial_byte(major_type::tag,
                                                    std::to_underlying(rfc8949::tag_number::unsigned_bignum) +
                                                        static_cast<std::uint64_t>(sign & 1));
                magnitude ^= sign;
            }
            auto const bytes = detail::heads::big_endian(magnitude);
            std::copy(bytes.begin(), bytes.end(), field.template last<sizeof(U)>().begin());
#endif
        } else if constexpr (std::unsigned_integral<U>) {
            auto const bytes = detail::heads::big_endian(value);
            std::copy(bytes.begin(), bytes.end(), field.template last<sizeof(U)>().begin());
        } else if constexpr (std::signed_integral<U>) {
            using M = std::make_unsigned_t<U>;
            M const sign = static_cast<M>(value >> std::numeric_limits<U>::digits);
            field.front() =
                detail::heads::initial_byte(static_cast<major_type>(sign & 1),
                                    static_cast<std::uint64_t>(
                                        std::to_underlying(rfc8949::additional_information::one_byte_argument) +
                                        std::countr_zero(sizeof(U))));
            auto const bytes = detail::heads::big_endian(static_cast<M>(static_cast<M>(value) ^ sign));
            std::copy(bytes.begin(), bytes.end(), field.template last<sizeof(U)>().begin());
        } else if constexpr (std::is_floating_point_v<U>) {
            auto const bits = detail::heads::big_endian(float_bits(value));
            std::copy(bits.begin(), bits.end(), field.template last<bits.size()>().begin());
        } else if constexpr (requires { fixed_length<U>::value; }) {
            using E = typename fixed_length<U>::element;
            constexpr std::size_t n = fixed_length<U>::value;
            if constexpr (std::same_as<E, char> || std::same_as<E, char8_t> || std::same_as<E, unsigned char> ||
                          std::same_as<E, std::byte>) {
                auto const from = std::as_bytes(std::span(value));
                std::copy(from.begin(), from.end(), std::as_writable_bytes(field.template last<n>()).begin());
            } else {
                constexpr std::size_t head = detail::heads::head_size(n);
                static_assert(detail::validity::checked_mul(n, fixed_size<E, Root>())
                                      .and_then([](std::size_t const elements) {
                                          return detail::validity::checked_add(head, elements);
                                      })
                                      .value_or(std::numeric_limits<std::size_t>::max()) <=
                                  fixed_size<U, Root>(),
                              "The elements must lie inside the field.");
                std::size_t at = head;
                for (auto const &e : value) {
                    position = encode_value<Root, E, Exact, D>(out, field.subspan(at).template first<fixed_size<E, Root>()>(), e, position);
                    at += fixed_size<E, Root>();
                }
            }
        } else if constexpr (has_describe_members<U>) {
            for_each_field<U>([&] CBOR_ALWAYS_INLINE(auto i) {
                constexpr std::size_t I = decltype(i)::value;
                using M = describe::member_t<U, I>;
                position = encode_value<Root, M, Exact, D>(
                    out, field.template subspan<member_offset<U, I, Root>(), fixed_size<M, Root>()>(), describe::get<I>(value), position);
            });
        } else if constexpr (is_inline_optional<U>) {
            using E = typename U::value_type;
            auto const inner = field.template subspan<inline_optional_head, fixed_size<E, Root>()>();
            if (value.has_value()) {
                field.template subspan<1, 1>().front() =
                    detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::true_value));
                copy_zero_initialized<Root, E>(inner);
                position = encode_value<Root, E, Exact, D>(out, inner, *value, position);
            } else {
                for (std::size_t k = 0; k < reference_count<E>(); ++k) {
                    detail::heads::write_u32(out, item_entries_at<Root, D>() + sizeof(std::uint32_t) * position.index++,
                                             position.position);
                    out[position.position++] = detail::heads::initial_byte(major_type::simple,
                                                                           std::to_underlying(simple_value::undefined));
                }
            }
        } else {
            position = encode_reference<Root, Exact, D>(out, field, value, position);
        }
        return position;
    }

    template <class U>
    static consteval std::size_t member_named(std::string_view const name)
    {
        std::size_t found = describe::members_count<U>;
        for_each_field<U>([&](auto i) {
            if (describe::key_of<U, decltype(i)::value>.text == name)
                found = decltype(i)::value;
        });
        return found;
    }

    static consteval std::size_t step_end(std::string_view const path, std::size_t const at)
    {
        std::string_view const rest{std::span(path).subspan(std::min(at + 1, path.size()))};
        return path.size() - rest.size() +
               static_cast<std::size_t>(std::ranges::find_first_of(rest, std::string_view(".[")) - rest.begin());
    }

    static consteval std::size_t index_end(std::string_view const path, std::size_t const at)
    {
        std::string_view const rest{std::span(path).subspan(std::min(at + 1, path.size()))};
        return path.size() - rest.size() + static_cast<std::size_t>(std::ranges::find(rest, ']') - rest.begin());
    }

    template <class T>
    static consteval std::size_t index_of(std::string_view const digits)
    {
        std::size_t value = 0;
        auto const [end, ec] = std::from_chars(digits.data(), std::to_address(digits.end()), value);
        if (ec != std::errc{} || end != std::to_address(digits.end())) [[unlikely]]
            return detail::no_fixed_size<T>();
        return value;
    }

    template <class T>
    static T read_fixed_value(std::span<char const, fixed_size<T, T>()> const field)
    {
        using U = std::remove_cv_t<T>;
        auto const head = static_cast<unsigned char>(field.front());
        if constexpr (std::same_as<U, bool>) {
            return (head & 1) != 0;
        } else if constexpr (has_fixed_underlying_type<U>) {
            return static_cast<U>(read_fixed_value<std::underlying_type_t<U>>(field));
#ifdef CBOR_HAS_INT128
        } else if constexpr (std::same_as<U, int128> || std::same_as<U, uint128>) {
            uint128 const magnitude = detail::heads::read_unsigned128(field.template last<sizeof(U)>());
            if constexpr (std::same_as<U, int128>) {
                uint128 const sign = -static_cast<uint128>(head & 1);
                return static_cast<U>(magnitude ^ sign);
            } else {
                return magnitude;
            }
#endif
        } else if constexpr (std::unsigned_integral<U>) {
            return detail::heads::read_unsigned<U>(field.template last<sizeof(U)>());
        } else if constexpr (std::signed_integral<U>) {
            using M = std::make_unsigned_t<U>;
            M const sign = static_cast<M>(-static_cast<M>((head >> rfc8949::additional_information_bits) & 1));
            return static_cast<U>(detail::heads::read_unsigned<M>(field.template last<sizeof(M)>()) ^ sign);
        } else {
            using B = decltype(float_bits(U{}));
#if defined(CBOR_HAS_INT128) && defined(__STDCPP_FLOAT128_T__)
            if constexpr (std::same_as<B, uint128>) {
                auto const bits = detail::heads::read_unsigned128(field.template last<sizeof(B)>());
                return static_cast<U>(std::bit_cast<std::float128_t>(bits));
            } else
#endif
            {
                auto const bits = detail::heads::read_unsigned<B>(field.template last<sizeof(B)>());
#if defined(__STDCPP_FLOAT16_T__)
                using F = std::conditional_t<sizeof(B) == sizeof(std::uint16_t), std::float16_t,
                                             std::conditional_t<sizeof(B) == sizeof(std::uint32_t), float,
                                                                double>>;
#if defined(__STDCPP_BFLOAT16_T__)
                if constexpr (std::same_as<U, std::bfloat16_t>)
                    if (static_cast<std::uint16_t>(bits) == 0)
                        return std::bit_cast<std::bfloat16_t>(static_cast<std::uint16_t>(bits >> std::numeric_limits<std::uint16_t>::digits));
#endif
                return static_cast<U>(std::bit_cast<F>(bits));
#else
                if constexpr (sizeof(B) == sizeof(std::uint16_t))
                    return static_cast<U>(detail::ieee754::float_decode_binary16(bits));
                else
                    return static_cast<U>(
                        std::bit_cast<std::conditional_t<sizeof(B) == sizeof(std::uint32_t), float,
                                                         double>>(bits));
#endif
            }
        }
    }

    template <class Root, class A, std::size_t N>
    CBOR_ALWAYS_INLINE static bool item_head_valid(std::span<char const, N> const field)
    {
        if constexpr (has_describe_members<A>) {
            return class_tag_valid<Root, A>(field);
        } else {
            static constexpr item_heads h = item_heads_of<A>();
            static_assert(N != std::dynamic_extent && N >= h.size, "The field must hold the whole head.");
            return std::ranges::any_of(std::span(h.prefixes).first(h.count), [field](auto const &prefix) {
                return std::ranges::equal(field.template first<h.size>(), std::span(prefix).template first<h.size>());
            });
        }
    }

    template <class T>
    CBOR_ALWAYS_INLINE static bool fixed_head_valid(std::span<char const, fixed_size<T, T>()> const field)
    {
        return item_head_valid<void, std::remove_cv_t<T>>(field);
    }

    template <class Root, class U, std::size_t N>
    CBOR_ALWAYS_INLINE static bool class_tag_valid(std::span<char const, N> const field)
    {
        constexpr std::size_t n = detail::heads::head_size(*tag_number_of<U>());
        static_assert(N != std::dynamic_extent && N >= n, "The field must hold the whole tag head.");
        static_assert(zero_initialized<Root, U>().size() >= n, "The zero-initialized encoding must hold the whole tag head.");
        std::span<char const, n> const expected = zero_initialized<Root, U>().template first<n>();
        return std::ranges::equal(field.template first<n>(), expected);
    }

    template <class Root, class U>
    CBOR_ALWAYS_INLINE static bool presence_head_valid(std::span<char const, fixed_size<U, Root>()> const field)
    {
        char const present = field.template subspan<1, 1>().front();
        return field.front() == zero_initialized<Root, U>().front() &&
               (present == detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::true_value)) ||
                present == detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::false_value)));
    }

    template <class Root, class U>
    CBOR_ALWAYS_INLINE static bool fixed_length_head_valid(std::span<char const, fixed_size<U, Root>()> const field)
    {
        constexpr std::size_t head = detail::heads::head_size(fixed_length<U>::value);
        static_assert(zero_initialized<Root, U>().size() >= head, "The zero-initialized encoding must hold the whole head.");
        std::span<char const, head> const expected = zero_initialized<Root, U>().template first<head>();
        return std::ranges::equal(field.template first<head>(), expected);
    }

    static constexpr error error_of_refused_field(std::span<char const> const field)
    {
        auto const h = detail::heads::read_raw_head<false>(std::string_view(field.begin(), field.end()),
                                                           detail::validity::offset{});
        if (h && h->major == major_type::tag && detail::validity::tag_refused_by_value_types(h->argument))
            return error::invalid_tag;
        return error::incorrect_type;
    }

    struct reference {
        std::size_t data;
        std::size_t length;
    };

    struct variant_reference {
        std::size_t data;
        std::size_t size;
        std::size_t index;
    };

    struct item_bounds {
        std::size_t at;
        std::size_t end;
    };

    static constexpr char reference_tag_byte =
        detail::heads::initial_byte(major_type::tag, std::to_underlying(packed_cbor::tag_number::reference));

    template <class Root, bool Verified = true>
    CBOR_ALWAYS_INLINE static std::expected<std::size_t, error> read_shared_index(std::span<char const, dynamic_type_sizes> const field)
    {
        constexpr std::size_t first = first_item_index_of<Root>() - shared_first;
        auto const info = static_cast<unsigned char>(field[1]);
        if constexpr (Verified)
            if (field[0] != reference_tag_byte ||
                (info & static_cast<unsigned char>(~(1 << rfc8949::additional_information_bits))) != std::to_underlying(rfc8949::additional_information::four_byte_argument))
                [[unlikely]]
                return std::unexpected(error_of_refused_field(field));
        std::size_t const m = 2 * std::size_t{detail::heads::read_unsigned<std::uint32_t>(field.subspan<2, sizeof(std::uint32_t)>())} + ((info >> rfc8949::additional_information_bits) & 1);
        if constexpr (Verified)
            if (m < first) [[unlikely]]
                return std::unexpected(error::unpopulated_table_index);
        return m - first;
    }

    template <class Root, class S, bool Verified = true>
    CBOR_ALWAYS_INLINE static std::expected<reference, error> read_fixed_array(std::string_view const encoded, std::size_t const item,
                                                                               std::size_t const end)
    {
        static constexpr auto head = fixed_array_head<Root, S>();
        constexpr std::size_t data = head.size() + sizeof(std::uint32_t);
        if (auto const fits = detail::validity::check_bytes_left(data, end - item); !fits) [[unlikely]]
            return std::unexpected(fits.error());
        if constexpr (Verified)
            if (!std::ranges::equal(std::span<char const>(encoded).subspan(item).template first<head.size()>(), head)) [[unlikely]]
                return std::unexpected(
                    error_of_refused_field(std::span<char const>(encoded).subspan(item, end - item)));
        std::size_t const length = detail::heads::read_unsigned<std::uint32_t>(
            std::span<char const>(encoded).subspan(item + head.size()).template first<sizeof(std::uint32_t)>());
        if (auto const fits = detail::validity::check_bytes_left(length, end - item - data); !fits)
            [[unlikely]]
            return std::unexpected(fits.error());
        if constexpr (Verified)
            if (error const r =
                    detail::validity::check_whole_elements(length, fixed_width<S>()).error_or(error{});
                r != error{}) [[unlikely]]
                return std::unexpected(r);
        if (error const r =
                detail::validity::check_argument<true>(major_type::byte_string, length).error_or(error{});
            r != error{}) [[unlikely]]
            return std::unexpected(r);
        return reference{item + data, length / fixed_width<S>()};
    }

    template <class M, bool Verified = true>
    CBOR_ALWAYS_INLINE static std::expected<M, error> read_fixed_leaf(std::span<char const, sizeof(fixed_leaf_t<M>)> const in)
    {
        using L = fixed_leaf_t<M>;
        L const value = read_typed_array_element<L>(in);
        if constexpr (std::same_as<M, bool>) {
            if constexpr (Verified)
                if (value > 1) [[unlikely]]
                    return std::unexpected(error::incorrect_type);
            return value != 0;
        } else {
            return static_cast<M>(value);
        }
    }

    template <class Root, major_type Major, class E, bool Verified = true>
    CBOR_ALWAYS_INLINE static std::expected<reference, error>
    read_item_reference(std::string_view const encoded, std::size_t const item, std::size_t const end,
                        std::size_t const element)
    {
        if constexpr (fixed_struct_valid<E>()) {
            return read_fixed_array<Root, E, Verified>(encoded, item, end);
        } else if constexpr (is_typed_array_element<E>) {
            static_assert(detail::validity::typed_array_element_size(typed_array_tag<E>()) == sizeof(E),
                          "The elements of the typed array tag of E are sizeof(E) bytes.");
            if (auto const fits = detail::validity::check_bytes_left(typed_array_head, end - item); !fits)
                [[unlikely]]
                return std::unexpected(fits.error());
            static constexpr std::array head{
                detail::heads::initial_byte(major_type::tag,
                                    std::to_underlying(rfc8949::additional_information::one_byte_argument)),
                static_cast<char>(typed_array_tag<E>()),
                detail::heads::initial_byte(major_type::byte_string,
                                    std::to_underlying(rfc8949::additional_information::four_byte_argument))};
            if constexpr (Verified)
                if (!std::ranges::equal(std::span<char const>(encoded).subspan(item).template first<head.size()>(), head)) [[unlikely]]
                    return std::unexpected(
                        error_of_refused_field(std::span<char const>(encoded).subspan(item, end - item)));
            std::size_t const size =
                detail::heads::read_unsigned<std::uint32_t>(std::span<char const>(encoded).subspan(item + head.size()).template first<sizeof(std::uint32_t)>());
            if (auto const fits = detail::validity::check_bytes_left(size, end - item - typed_array_head);
                !fits) [[unlikely]]
                return std::unexpected(fits.error());
            if constexpr (Verified)
                if (!detail::validity::check_typed_array(typed_array_tag<E>(), size)) [[unlikely]]
                    return std::unexpected(error::inadmissible_type_for_tag_content);
            if (error const r =
                    detail::validity::check_argument<true>(major_type::byte_string, size).error_or(error{});
                r != error{}) [[unlikely]]
                return std::unexpected(r);
            return reference{item + typed_array_head, size / sizeof(E)};
        } else {
            if (auto const fits = detail::validity::check_bytes_left(item_head, end - item); !fits)
                [[unlikely]]
                return std::unexpected(fits.error());
            if constexpr (Verified)
                if (encoded[item] !=
                    detail::heads::initial_byte(Major,
                                        std::to_underlying(rfc8949::additional_information::four_byte_argument)))
                    [[unlikely]]
                    return std::unexpected(
                        error_of_refused_field(std::span<char const>(encoded).subspan(item, end - item)));
            std::size_t const length =
                detail::heads::read_unsigned<std::uint32_t>(std::span<char const>(encoded).subspan(item + detail::heads::initial_byte_size).template first<sizeof(std::uint32_t)>());
            auto const size = detail::validity::checked_mul(length, element);
            if (!size || !detail::validity::bytes_fit(*size, end - item - item_head)) [[unlikely]]
                return std::unexpected(error::too_little_data);
            if (error const r = detail::validity::check_argument<true>(Major, length).error_or(error{});
                r != error{}) [[unlikely]]
                return std::unexpected(r);
            return reference{item + item_head, length};
        }
    }

    CBOR_ALWAYS_INLINE static std::size_t directory_entry(std::string_view const encoded, detail::directory const dir, std::size_t const j)
    {
        return detail::heads::read_unsigned<std::uint32_t>(
            std::span<char const>(encoded).subspan(dir.at + sizeof(std::uint32_t) * j).template first<sizeof(std::uint32_t)>());
    }

    template <class Root, bool Verified, bool InRoot>
    CBOR_ALWAYS_INLINE static std::expected<item_bounds, error> read_item_bounds(std::string_view const encoded,
                                                                                 detail::directory const dir, std::size_t const j)
    {
        if constexpr (Verified || !InRoot)
            if (!detail::validity::check_index(j, dir.count)) [[unlikely]]
                return std::unexpected(error::unpopulated_table_index);
        std::size_t const item = directory_entry(encoded, dir, j);
        std::size_t end = dir.end;
        std::size_t first = dir.at + sizeof(std::uint32_t) * reference_count<Root>();
        if constexpr (Verified) {
            first = dir.at + sizeof(std::uint32_t) * dir.count;
            if (j + 1 < dir.count)
                end = directory_entry(encoded, dir, j + 1);
        }
        if (auto const inside = detail::validity::check_subrange(item, end, first, dir.end); !inside) [[unlikely]]
            return std::unexpected(inside.error());
        return item_bounds{item, end};
    }

    template <class Root, major_type Major, class E, bool Verified, bool InRoot>
    CBOR_ALWAYS_INLINE static std::expected<reference, error>
    read_item(std::string_view const encoded, detail::directory const dir, std::size_t const j,
              std::size_t const element)
    {
        auto const bounds = read_item_bounds<Root, Verified, InRoot>(encoded, dir, j);
        if (!bounds) [[unlikely]]
            return std::unexpected(bounds.error());
        if constexpr (Verified) {
            auto const r = read_item_reference<Root, Major, E, Verified>(encoded, bounds->at, bounds->end, element);
            if (!r) [[unlikely]]
                return std::unexpected(r.error());
            std::size_t const data = r->data;
            std::size_t const length = r->length;
            if (data + length * element != bounds->end) [[unlikely]]
                return std::unexpected(error::syntax_error);
            return reference{data, length};
        } else {
            return read_item_reference<Root, Major, E, Verified>(encoded, bounds->at, bounds->end, element);
        }
    }

    template <class Root, bool Verified>
    CBOR_ALWAYS_INLINE static std::expected<void, error> check_reference_index(std::span<char const, dynamic_type_sizes> const field,
                                                                               std::size_t const j)
    {
        if constexpr (Verified) {
            auto const read = read_shared_index<Root, true>(field);
            if (!read) [[unlikely]]
                return std::unexpected(read.error());
            if (*read != j) [[unlikely]]
                return std::unexpected(error::unpopulated_table_index);
        }
        return {};
    }

    template <class Root, major_type Major, class E = void, bool Verified = true, bool InRoot = false>
    CBOR_ALWAYS_INLINE static std::expected<reference, error>
    read_reference(std::string_view const encoded, std::span<char const, dynamic_type_sizes> const field,
                   detail::directory const dir, std::size_t const j, std::size_t const element)
    {
        if (auto const checked = check_reference_index<Root, Verified>(field, j); !checked) [[unlikely]]
            return std::unexpected(checked.error());
        return read_item<Root, Major, E, Verified, InRoot>(encoded, dir, j, element);
    }

    template <class Root, class V, std::size_t K = 0>
    CBOR_ALWAYS_INLINE static std::expected<variant_reference, error>
    read_variant_item(std::string_view const encoded, std::size_t const item, std::size_t const end,
                      error const fault = error::incorrect_type)
    {
        if constexpr (K == std::variant_size_v<V>) {
            if (fault == error::incorrect_type)
                return std::unexpected(
                    error_of_refused_field(std::span<char const>(encoded).subspan(item, end - item)));
            return std::unexpected(fault);
        } else {
            using A = std::remove_cv_t<std::variant_alternative_t<K, V>>;
            constexpr std::size_t n = item_heads_of<A>().size;
            if (!detail::validity::check_bytes_left(n, end - item)) [[unlikely]]
                return read_variant_item<Root, V, K + 1>(encoded, item, end, error::too_little_data);
            if (!item_head_valid<Root, A>(std::span<char const>(encoded).subspan(item).template first<n>()))
                return read_variant_item<Root, V, K + 1>(encoded, item, end, fault);
            if constexpr (is_string_alternative<A>) {
                auto const r = read_item_reference<Root, is_text_range<A> ? major_type::text_string : major_type::byte_string,
                                                   void, false>(encoded, item, end, 1);
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                return variant_reference{r->data, r->length, K};
            } else {
                if (auto const fits = detail::validity::check_bytes_left(fixed_size<A, Root>(), end - item);
                    !fits) [[unlikely]]
                    return std::unexpected(fits.error());
                return variant_reference{item, fixed_size<A, Root>(), K};
            }
        }
    }

    template <class Root, class V, bool Verified = true, bool InRoot = false>
    CBOR_ALWAYS_INLINE static std::expected<variant_reference, error>
    read_variant_reference(std::string_view const encoded, std::span<char const, dynamic_type_sizes> const field,
                           detail::directory const dir, std::size_t const j)
    {
        if (auto const checked = check_reference_index<Root, Verified>(field, j); !checked) [[unlikely]]
            return std::unexpected(checked.error());
        auto const bounds = read_item_bounds<Root, Verified, InRoot>(encoded, dir, j);
        if (!bounds) [[unlikely]]
            return std::unexpected(bounds.error());
        auto const r = read_variant_item<Root, V>(encoded, bounds->at, bounds->end);
        if constexpr (Verified)
            if (r && r->data + r->size != bounds->end) [[unlikely]]
                return std::unexpected(error::syntax_error);
        return r;
    }

    template <class Root, class E, bool Verified>
    CBOR_ALWAYS_INLINE static std::expected<std::size_t, error> record_base(std::span<char const, fixed_size<E, Root>()> const record)
    {
        if constexpr (reference_count<E>() == 0)
            return 0;
        else
            return read_shared_index<Root, Verified>(
                record.template subspan<first_reference_offset<E, Root>(), dynamic_type_sizes>());
    }

    template <class T, description_place D>
    static bool packing_prefix_valid(std::string_view const encoded)
    {
        static constexpr auto prefix = packing_prefix_of<T, D>();
        constexpr std::size_t head = directory_head_at<T, D>();
        return detail::validity::bytes_fit(head + detail::heads::initial_byte_size, encoded.size()) &&
               std::ranges::equal(std::span(encoded).template first<table_count_at>(),
                                  std::span(prefix).template first<table_count_at>()) &&
               std::ranges::equal(std::span(encoded).template subspan<table_count_end, prefix.size() - table_count_end>(),
                                  std::span(prefix).template subspan<table_count_end>()) &&
               encoded[head] ==
                   detail::heads::initial_byte(
                       major_type::byte_string,
                       std::to_underlying(rfc8949::additional_information::four_byte_argument));
    }

    template <class T, description_place D>
    static bool packing_prefix_contradicted(std::string_view const encoded)
    {
        static constexpr auto prefix = packing_prefix_of<T, D>();
        constexpr std::size_t head = directory_head_at<T, D>();
        auto const differs = [encoded](std::size_t const from, std::size_t const to) {
            std::size_t const until = std::min(to, encoded.size());
            return from < until && !std::ranges::equal(std::span(encoded).subspan(from, until - from),
                                                       std::span(prefix).subspan(from, until - from));
        };
        return differs(0, table_count_at) || differs(table_count_end, prefix.size()) ||
               (head < encoded.size() &&
                encoded[head] != detail::heads::initial_byte(
                                     major_type::byte_string,
                                     std::to_underlying(rfc8949::additional_information::four_byte_argument)));
    }

    template <class T>
    static bool rump_valid(std::string_view const encoded, std::size_t const at)
    {
        static constexpr auto rump = rump_of<T>();
        return std::ranges::equal(std::span(encoded).subspan(at).template first<rump.size()>(), rump);
    }

    template <class T, description_place D>
    CBOR_ALWAYS_INLINE static std::expected<std::size_t, error> message_end(std::string_view const encoded)
    {
        if (auto const fits = detail::validity::check_bytes_left(least_size_of<T, D>(), encoded.size()); !fits) [[unlikely]]
            return std::unexpected(fits.error());
        std::size_t const end = detail::heads::read_unsigned<std::uint32_t>(
            std::span<char const>(encoded).template subspan<directory_at<T, D>(), sizeof(std::uint32_t)>());
        if (!detail::validity::bytes_fit(end, encoded.size()) ||
            !detail::validity::bytes_fit(rump_of<T>().size(), encoded.size() - end)) [[unlikely]]
            return std::unexpected(error::too_little_data);
        return end;
    }

    template <class T, description_place D>
    static error too_little_data_if_truncated(std::string_view const encoded, error const e)
    {
        if (e == error::too_little_data)
            return packing_prefix_contradicted<T, D>(encoded) ? error::incorrect_type : e;
        if (!packing_prefix_valid<T, D>(encoded))
            return e;
        if (auto const end = message_end<T, D>(encoded); !end)
            return error::too_little_data;
        else if (rump_valid<T>(encoded, *end))
            return e;
        detail::heads::decoder<true> d{encoded};
        if (detail::heads::skip_items(d, 1).error_or(error{}) != error::too_little_data)
            return e;
        return error::too_little_data;
    }

    template <class T, description_place D>
    CBOR_ALWAYS_INLINE static std::expected<detail::directory, error> read_directory(std::string_view const encoded)
    {
        constexpr std::size_t at = item_entries_at<T, D>();
        auto const end = message_end<T, D>(encoded);
        if (!end) [[unlikely]]
            return std::unexpected(end.error());
        std::size_t const length = detail::heads::read_unsigned<std::uint32_t>(
            std::span<char const>(encoded).template subspan<directory_head_at<T, D>() + detail::heads::initial_byte_size,
                                                            sizeof(std::uint32_t)>());
        std::size_t const entries = std::max(length / sizeof(std::uint32_t), 1uz) - 1;
        return detail::directory{at, std::min(entries, (encoded.size() - at) / sizeof(std::uint32_t)), *end};
    }

    template <std::size_t N>
    [[nodiscard, gnu::always_inline]] static fixed<N> block_at(cursor const &message, budget &work,
                                                              std::size_t const at) noexcept
    {
        return message.again(message.left(), work).skip(at).template take<N>().value;
    }

    template <class T>
    static T read_fixed_value(fixed<fixed_size<T, T>()> const field) noexcept
    {
        using U = std::remove_cv_t<T>;
        constexpr std::size_t size = fixed_size<T, T>();
        auto const head = std::to_integer<unsigned char>(field.template byte<0>());
        if constexpr (std::same_as<U, bool>) {
            return (head & 1) != 0;
        } else if constexpr (has_fixed_underlying_type<U>) {
            return static_cast<U>(read_fixed_value<std::underlying_type_t<U>>(field));
#ifdef CBOR_HAS_INT128
        } else if constexpr (std::same_as<U, int128> || std::same_as<U, uint128>) {
            uint128 const magnitude = read_unsigned128(field.template part<size - sizeof(U), sizeof(U)>());
            if constexpr (std::same_as<U, int128>) {
                uint128 const sign = -static_cast<uint128>(head & 1);
                return static_cast<U>(magnitude ^ sign);
            } else {
                return magnitude;
            }
#endif
        } else if constexpr (std::unsigned_integral<U>) {
            return field.template part<size - sizeof(U), sizeof(U)>().template big_endian<U>();
        } else if constexpr (std::signed_integral<U>) {
            using M = std::make_unsigned_t<U>;
            M const sign = static_cast<M>(-static_cast<M>((head >> rfc8949::additional_information_bits) & 1));
            return static_cast<U>(field.template part<size - sizeof(M), sizeof(M)>().template big_endian<M>() ^ sign);
        } else {
            using B = decltype(float_bits(U{}));
#if defined(CBOR_HAS_INT128) && defined(__STDCPP_FLOAT128_T__)
            if constexpr (std::same_as<B, uint128>) {
                auto const bits = read_unsigned128(field.template part<size - sizeof(B), sizeof(B)>());
                return static_cast<U>(std::bit_cast<std::float128_t>(bits));
            } else
#endif
            {
                auto const bits = field.template part<size - sizeof(B), sizeof(B)>().template big_endian<B>();
#if defined(__STDCPP_FLOAT16_T__)
                using F = std::conditional_t<sizeof(B) == sizeof(std::uint16_t), std::float16_t,
                                             std::conditional_t<sizeof(B) == sizeof(std::uint32_t), float,
                                                                double>>;
#if defined(__STDCPP_BFLOAT16_T__)
                if constexpr (std::same_as<U, std::bfloat16_t>)
                    if (static_cast<std::uint16_t>(bits) == 0)
                        return std::bit_cast<std::bfloat16_t>(static_cast<std::uint16_t>(bits >> std::numeric_limits<std::uint16_t>::digits));
#endif
                return static_cast<U>(std::bit_cast<F>(bits));
#else
                if constexpr (sizeof(B) == sizeof(std::uint16_t))
                    return static_cast<U>(detail::ieee754::float_decode_binary16(bits));
                else
                    return static_cast<U>(
                        std::bit_cast<std::conditional_t<sizeof(B) == sizeof(std::uint32_t), float,
                                                         double>>(bits));
#endif
            }
        }
    }

#ifdef CBOR_HAS_INT128
    static uint128 read_unsigned128(fixed<sizeof(uint128)> const field) noexcept
    {
        auto const high = static_cast<uint128>(
            field.template part<0, sizeof(std::uint64_t)>().template big_endian<std::uint64_t>());
        auto const low = static_cast<uint128>(
            field.template part<sizeof(std::uint64_t), sizeof(std::uint64_t)>().template big_endian<std::uint64_t>());
        return high << std::numeric_limits<std::uint64_t>::digits | low;
    }
#endif

    template <class Root, class A, std::size_t N>
    [[gnu::always_inline]] static bool item_head_valid(fixed<N> const field) noexcept
    {
        if constexpr (has_describe_members<A>) {
            return class_tag_valid<Root, A>(field);
        } else {
            static constexpr item_heads h = item_heads_of<A>();
            static_assert(N >= h.size, "The field must hold the whole head.");
            return std::ranges::any_of(std::span(h.prefixes).first(h.count), [field](auto const &prefix) {
                return field.template part<0, h.size>() == std::span(prefix).template first<h.size>();
            });
        }
    }

    template <class T>
    [[gnu::always_inline]] static bool fixed_head_valid(fixed<fixed_size<T, T>()> const field) noexcept
    {
        return item_head_valid<void, std::remove_cv_t<T>>(field);
    }

    template <class Root, class U, std::size_t N>
    [[gnu::always_inline]] static bool class_tag_valid(fixed<N> const field) noexcept
    {
        constexpr std::size_t n = detail::heads::head_size(*tag_number_of<U>());
        static_assert(N >= n, "The field must hold the whole tag head.");
        static_assert(zero_initialized<Root, U>().size() >= n, "The zero-initialized encoding must hold the whole tag head.");
        std::span<char const, n> const expected = zero_initialized<Root, U>().template first<n>();
        return field.template part<0, n>() == expected;
    }

    template <class Root, class U>
    [[gnu::always_inline]] static bool presence_head_valid(fixed<fixed_size<U, Root>()> const field) noexcept
    {
        char const present = std::to_integer<char>(field.template byte<1>());
        return std::to_integer<char>(field.template byte<0>()) == zero_initialized<Root, U>().front() &&
               (present == detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::true_value)) ||
                present == detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::false_value)));
    }

    template <class Root, class U>
    [[gnu::always_inline]] static bool fixed_length_head_valid(fixed<fixed_size<U, Root>()> const field) noexcept
    {
        constexpr std::size_t head = detail::heads::head_size(fixed_length<U>::value);
        static_assert(zero_initialized<Root, U>().size() >= head, "The zero-initialized encoding must hold the whole head.");
        std::span<char const, head> const expected = zero_initialized<Root, U>().template first<head>();
        return field.template part<0, head>() == expected;
    }

    struct element_bytes {
        cursor bytes;
        std::size_t count;
    };

    struct alternative_bytes {
        cursor bytes;
        std::size_t index;
    };

    [[nodiscard, gnu::cold]] static error error_of_refused_field(cursor field) noexcept
    {
        auto [rest, h] = read_head(std::move(field));
        if (rest && static_cast<major_type>(h.major()) == major_type::tag &&
            detail::validity::tag_refused_by_value_types(h.argument))
            return error::invalid_tag;
        return error::incorrect_type;
    }

    [[nodiscard, gnu::cold]] static taken<element_bytes> no_elements(error const refused) noexcept
    {
        return {cursor::fail(refused), element_bytes{cursor::fail(refused), 0}};
    }

    template <class Root, bool Verified = true>
    [[nodiscard, gnu::always_inline]] static std::expected<std::size_t, error>
    read_shared_index(fixed<dynamic_type_sizes> const field, budget &work) noexcept
    {
        constexpr std::size_t first = first_item_index_of<Root>() - shared_first;
        auto const info = std::to_integer<unsigned char>(field.template byte<1>());
        if constexpr (Verified)
            if (std::to_integer<char>(field.template byte<0>()) != reference_tag_byte ||
                (info & static_cast<unsigned char>(~(1 << rfc8949::additional_information_bits))) != std::to_underlying(rfc8949::additional_information::four_byte_argument))
                [[unlikely]]
                return std::unexpected(error_of_refused_field(field.again(work)));
        std::size_t const m = 2 * std::size_t{field.template part<2, sizeof(std::uint32_t)>().template big_endian<std::uint32_t>()} + ((info >> rfc8949::additional_information_bits) & 1);
        if constexpr (Verified)
            if (m < first) [[unlikely]]
                return std::unexpected(error::unpopulated_table_index);
        return m - first;
    }

    template <class Root, class S, bool Verified = true>
    [[nodiscard, gnu::always_inline]] static taken<element_bytes> read_fixed_array(cursor item) noexcept
    {
        static constexpr auto head = fixed_array_head<Root, S>();
        constexpr std::size_t data = head.size() + sizeof(std::uint32_t);
        fixed<data> block;
        if (!item.peek(block)) [[unlikely]]
            return no_elements(error::too_little_data);
        if constexpr (Verified)
            if (!(block.template part<0, head.size()>() == std::span<char const, head.size()>(head))) [[unlikely]]
                return no_elements(error_of_refused_field(std::move(item)));
        std::size_t const length =
            block.template part<head.size(), sizeof(std::uint32_t)>().template big_endian<std::uint32_t>();
        auto [rest, bytes_of_elements] = std::move(item).skip(data).enter(length);
        if (!rest) [[unlikely]]
            return {std::move(rest), element_bytes{std::move(bytes_of_elements), 0}};
        error refused{};
        if constexpr (Verified)
            refused = detail::validity::check_whole_elements(length, fixed_width<S>()).error_or(error{});
        if (refused == error{})
            refused = detail::validity::check_argument<true>(major_type::byte_string, length).error_or(error{});
        if (refused != error{}) [[unlikely]]
            return no_elements(refused);
        return {std::move(rest), element_bytes{std::move(bytes_of_elements), length / fixed_width<S>()}};
    }

    template <class M, bool Verified = true>
    [[gnu::always_inline]] static std::expected<M, error> read_fixed_leaf(fixed<sizeof(fixed_leaf_t<M>)> const in) noexcept
    {
        using L = fixed_leaf_t<M>;
        L const value = in.template little_endian<L>();
        if constexpr (std::same_as<M, bool>) {
            if constexpr (Verified)
                if (value > 1) [[unlikely]]
                    return std::unexpected(error::incorrect_type);
            return value != 0;
        } else {
            return static_cast<M>(value);
        }
    }

    template <class Root, major_type Major, class E, bool Verified = true>
    [[nodiscard, gnu::always_inline]] static taken<element_bytes> read_item_reference(cursor item,
                                                                                 std::size_t const element) noexcept
    {
        if constexpr (fixed_struct_valid<E>()) {
            return read_fixed_array<Root, E, Verified>(std::move(item));
        } else if constexpr (is_typed_array_element<E>) {
            static_assert(detail::validity::typed_array_element_size(typed_array_tag<E>()) == sizeof(E),
                          "The elements of the typed array tag of E are sizeof(E) bytes.");
            static constexpr std::array head{
                detail::heads::initial_byte(major_type::tag,
                                    std::to_underlying(rfc8949::additional_information::one_byte_argument)),
                static_cast<char>(typed_array_tag<E>()),
                detail::heads::initial_byte(major_type::byte_string,
                                    std::to_underlying(rfc8949::additional_information::four_byte_argument))};
            fixed<typed_array_head> block;
            if (!item.peek(block)) [[unlikely]]
                return no_elements(error::too_little_data);
            if constexpr (Verified)
                if (!(block.template part<0, head.size()>() == std::span<char const, head.size()>(head))) [[unlikely]]
                    return no_elements(error_of_refused_field(std::move(item)));
            std::size_t const size =
                block.template part<head.size(), sizeof(std::uint32_t)>().template big_endian<std::uint32_t>();
            auto [rest, bytes_of_elements] = std::move(item).skip(typed_array_head).enter(size);
            if (!rest) [[unlikely]]
                return {std::move(rest), element_bytes{std::move(bytes_of_elements), 0}};
            error refused{};
            if constexpr (Verified)
                if (!detail::validity::check_typed_array(typed_array_tag<E>(), size)) [[unlikely]]
                    refused = error::inadmissible_type_for_tag_content;
            if (refused == error{})
                refused = detail::validity::check_argument<true>(major_type::byte_string, size).error_or(error{});
            if (refused != error{}) [[unlikely]]
                return no_elements(refused);
            return {std::move(rest), element_bytes{std::move(bytes_of_elements), size / sizeof(E)}};
        } else {
            fixed<item_head> block;
            if (!item.peek(block)) [[unlikely]]
                return no_elements(error::too_little_data);
            if constexpr (Verified)
                if (std::to_integer<char>(block.template byte<0>()) !=
                    detail::heads::initial_byte(Major,
                                        std::to_underlying(rfc8949::additional_information::four_byte_argument)))
                    [[unlikely]]
                    return no_elements(error_of_refused_field(std::move(item)));
            std::size_t const length = block.template part<detail::heads::initial_byte_size, sizeof(std::uint32_t)>()
                                           .template big_endian<std::uint32_t>();
            auto const size = detail::validity::checked_mul(length, element);
            if (!size) [[unlikely]]
                return no_elements(error::too_little_data);
            auto [rest, bytes_of_elements] = std::move(item).skip(item_head).enter(*size);
            if (!rest) [[unlikely]]
                return {std::move(rest), element_bytes{std::move(bytes_of_elements), 0}};
            if (error const refused = detail::validity::check_argument<true>(Major, length).error_or(error{});
                refused != error{}) [[unlikely]]
                return no_elements(refused);
            return {std::move(rest), element_bytes{std::move(bytes_of_elements), length}};
        }
    }

    [[gnu::always_inline]] static std::size_t directory_entry(cursor const &message, budget &work,
                                                             detail::directory const dir, std::size_t const j) noexcept
    {
        return block_at<sizeof(std::uint32_t)>(message, work, dir.at + sizeof(std::uint32_t) * j)
            .template big_endian<std::uint32_t>();
    }

    template <class Root, bool Verified, bool InRoot>
    [[nodiscard, gnu::always_inline]] static cursor read_item_bounds(cursor const &message, budget &work,
                                                                     detail::directory const dir,
                                                                     std::size_t const j) noexcept
    {
        if constexpr (Verified || !InRoot)
            if (!detail::validity::check_index(j, dir.count)) [[unlikely]]
                return cursor::fail(error::unpopulated_table_index);
        std::size_t const item = directory_entry(message, work, dir, j);
        std::size_t end = dir.end;
        std::size_t first = dir.at + sizeof(std::uint32_t) * reference_count<Root>();
        if constexpr (Verified) {
            first = dir.at + sizeof(std::uint32_t) * dir.count;
            if (j + 1 < dir.count)
                end = directory_entry(message, work, dir, j + 1);
        }
        if (error const outside = detail::validity::check_subrange(item, end, first, dir.end).error_or(error{});
            outside != error{}) [[unlikely]]
            return cursor::fail(outside);
        return message.again(end, work).skip(item);
    }

    template <class Root, major_type Major, class E, bool Verified, bool InRoot>
    [[nodiscard, gnu::always_inline]] static element_bytes read_item(cursor const &message, budget &work,
                                                                detail::directory const dir, std::size_t const j,
                                                                std::size_t const element) noexcept
    {
        cursor item = read_item_bounds<Root, Verified, InRoot>(message, work, dir, j);
        if (!item) [[unlikely]]
            return {std::move(item), 0};
        auto [rest, read] = read_item_reference<Root, Major, E, Verified>(std::move(item), element);
        if (!rest) [[unlikely]]
            return {std::move(rest), 0};
        if constexpr (Verified)
            if (rest.left() != 0) [[unlikely]]
                return {cursor::fail(error::syntax_error), 0};
        return {std::move(read.bytes), read.count};
    }

    template <class Root, bool Verified>
    [[nodiscard, gnu::always_inline]] static error check_reference_index(fixed<dynamic_type_sizes> const field,
                                                                         budget &work, std::size_t const j) noexcept
    {
        if constexpr (Verified) {
            auto const read = read_shared_index<Root, true>(field, work);
            if (!read) [[unlikely]]
                return read.error();
            if (*read != j) [[unlikely]]
                return error::unpopulated_table_index;
        } else {
            static_cast<void>(field);
            static_cast<void>(work);
            static_cast<void>(j);
        }
        return error{};
    }

    template <class Root, major_type Major, class E = void, bool Verified = true, bool InRoot = false>
    [[nodiscard, gnu::always_inline]] static element_bytes read_reference(cursor const &message, budget &work,
                                                                     fixed<dynamic_type_sizes> const field,
                                                                     detail::directory const dir, std::size_t const j,
                                                                     std::size_t const element) noexcept
    {
        if (error const refused = check_reference_index<Root, Verified>(field, work, j); refused != error{}) [[unlikely]]
            return {cursor::fail(refused), 0};
        return read_item<Root, Major, E, Verified, InRoot>(message, work, dir, j, element);
    }

    template <class Root, class V, std::size_t K = 0>
    [[nodiscard, gnu::always_inline]] static taken<alternative_bytes>
    read_variant_item(cursor item, error const fault = error::incorrect_type) noexcept
    {
        if constexpr (K == std::variant_size_v<V>) {
            error const refused = fault == error::incorrect_type ? error_of_refused_field(std::move(item)) : fault;
            return {cursor::fail(refused), alternative_bytes{cursor::fail(refused), K}};
        } else {
            using A = std::remove_cv_t<std::variant_alternative_t<K, V>>;
            constexpr std::size_t n = item_heads_of<A>().size;
            fixed<n> block;
            if (!item.peek(block)) [[unlikely]]
                return read_variant_item<Root, V, K + 1>(std::move(item), error::too_little_data);
            if (!item_head_valid<Root, A>(block))
                return read_variant_item<Root, V, K + 1>(std::move(item), fault);
            if constexpr (is_string_alternative<A>) {
                auto [rest, read] =
                    read_item_reference<Root, is_text_range<A> ? major_type::text_string : major_type::byte_string, void,
                                        false>(std::move(item), 1);
                return {std::move(rest), alternative_bytes{std::move(read.bytes), K}};
            } else {
                auto [rest, record] = std::move(item).enter(fixed_size<A, Root>());
                return {std::move(rest), alternative_bytes{std::move(record), K}};
            }
        }
    }

    template <class Root, class V, bool Verified = true, bool InRoot = false>
    [[nodiscard, gnu::always_inline]] static alternative_bytes
    read_variant_reference(cursor const &message, budget &work, fixed<dynamic_type_sizes> const field,
                           detail::directory const dir, std::size_t const j) noexcept
    {
        if (error const refused = check_reference_index<Root, Verified>(field, work, j); refused != error{}) [[unlikely]]
            return {cursor::fail(refused), 0};
        cursor item = read_item_bounds<Root, Verified, InRoot>(message, work, dir, j);
        if (!item) [[unlikely]]
            return {std::move(item), 0};
        auto [rest, read] = read_variant_item<Root, V>(std::move(item));
        if (!rest) [[unlikely]]
            return {std::move(rest), 0};
        if constexpr (Verified)
            if (rest.left() != 0) [[unlikely]]
                return {cursor::fail(error::syntax_error), 0};
        return {std::move(read.bytes), read.index};
    }

    template <class Root>
    [[nodiscard]] static error undefined_items_valid(cursor const &message, budget &work, detail::directory const dir,
                                                     std::size_t const base, std::size_t const count) noexcept
    {
        for (std::size_t k = 0; k < count; ++k) {
            cursor item = read_item_bounds<Root, true, false>(message, work, dir, base + k);
            if (!item) [[unlikely]]
                return item.kind();
            fixed<detail::heads::initial_byte_size> only;
            if (item.left() != detail::heads::initial_byte_size || !item.peek(only) ||
                std::to_integer<char>(only.template byte<0>()) !=
                    detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::undefined)))
                [[unlikely]]
                return error::incorrect_type;
        }
        return error{};
    }

    template <class T, description_place D>
    static bool packing_prefix_valid(cursor const &message) noexcept
    {
        static constexpr auto prefix = packing_prefix_of<T, D>();
        constexpr std::size_t head = directory_head_at<T, D>();
        fixed<head + detail::heads::initial_byte_size> block;
        return message.peek(block) &&
               block.template part<0, table_count_at>() == std::span(prefix).template first<table_count_at>() &&
               block.template part<table_count_end, prefix.size() - table_count_end>() ==
                   std::span<char const, prefix.size() - table_count_end>(
                       std::span(prefix).template subspan<table_count_end>()) &&
               std::to_integer<char>(block.template byte<head>()) ==
                   detail::heads::initial_byte(
                       major_type::byte_string,
                       std::to_underlying(rfc8949::additional_information::four_byte_argument));
    }

    template <class T, description_place D>
    static bool packing_prefix_contradicted(cursor const &message, budget &work) noexcept
    {
        static constexpr auto prefix = packing_prefix_of<T, D>();
        constexpr std::size_t head = directory_head_at<T, D>();
        auto const differs = [&message, &work](std::size_t const from, std::size_t const to) {
            std::size_t const until = std::min(to, message.left());
            if (from >= until)
                return false;
            bytes const part = message.again(until, work).skip(from).take(until - from).value;
            return part.text() != std::string_view(prefix.begin(), prefix.end()).substr(from, until - from);
        };
        fixed<detail::heads::initial_byte_size> at_head;
        return differs(0, table_count_at) || differs(table_count_end, prefix.size()) ||
               (head < message.left() && message.again(message.left(), work).skip(head).peek(at_head) &&
                std::to_integer<char>(at_head.template byte<0>()) !=
                    detail::heads::initial_byte(major_type::byte_string,
                                                std::to_underlying(rfc8949::additional_information::four_byte_argument)));
    }

    template <class T>
    static bool rump_valid(cursor const &message, budget &work, std::size_t const at) noexcept
    {
        static constexpr auto rump = rump_of<T>();
        fixed<rump.size()> block;
        return message.again(message.left(), work).skip(at).peek(block) &&
               block == std::span<char const, rump.size()>(rump);
    }

    template <class T, description_place D>
    [[nodiscard, gnu::always_inline]] static std::expected<std::size_t, error> message_end(cursor const &message) noexcept
    {
        fixed<least_size_of<T, D>()> block;
        if (!message.peek(block)) [[unlikely]]
            return std::unexpected(error::too_little_data);
        std::size_t const end = block.template part<directory_at<T, D>(), sizeof(std::uint32_t)>()
                                    .template big_endian<std::uint32_t>();
        if (!detail::validity::bytes_fit(end, message.left()) ||
            !detail::validity::bytes_fit(rump_of<T>().size(), message.left() - end)) [[unlikely]]
            return std::unexpected(error::too_little_data);
        return end;
    }

    template <class T, description_place D>
    static error too_little_data_if_truncated(cursor const &message, budget &work, error const e) noexcept
    {
        if (e == error::too_little_data)
            return packing_prefix_contradicted<T, D>(message, work) ? error::incorrect_type : e;
        if (!packing_prefix_valid<T, D>(message))
            return e;
        if (auto const end = message_end<T, D>(message); !end)
            return error::too_little_data;
        else if (rump_valid<T>(message, work, *end))
            return e;
        if (well_formedness::skip_item<false>(message.again(message.left(), work)).kind() != error::too_little_data)
            return e;
        return error::too_little_data;
    }

    template <class T, description_place D>
    [[nodiscard, gnu::always_inline]] static std::expected<detail::directory, error>
    read_directory(cursor const &message) noexcept
    {
        constexpr std::size_t at = item_entries_at<T, D>();
        auto const end = message_end<T, D>(message);
        if (!end) [[unlikely]]
            return std::unexpected(end.error());
        fixed<least_size_of<T, D>()> block;
        static_cast<void>(message.peek(block));
        std::size_t const length =
            block.template part<directory_head_at<T, D>() + detail::heads::initial_byte_size, sizeof(std::uint32_t)>()
                .template big_endian<std::uint32_t>();
        std::size_t const entries = std::max(length / sizeof(std::uint32_t), 1uz) - 1;
        return detail::directory{at, std::min(entries, (message.left() - at) / sizeof(std::uint32_t)), *end};
    }

    template <class T, description_place D>
    static error packing_valid(cursor const &message, budget &work) noexcept
    {
        constexpr std::size_t at = item_entries_at<T, D>();
        fixed<least_size_of<T, D>()> block;
        if (!message.peek(block)) [[unlikely]]
            return error::too_little_data;
        if (!packing_prefix_valid<T, D>(message)) [[unlikely]]
            return error_of_refused_field(message.again(packing_prefix_of<T, D>().size(), work));
        auto const end = message_end<T, D>(message);
        if (!end) [[unlikely]]
            return end.error();
        std::size_t const length =
            block.template part<directory_head_at<T, D>() + detail::heads::initial_byte_size, sizeof(std::uint32_t)>()
                .template big_endian<std::uint32_t>();
        if (length < sizeof(std::uint32_t) || length % sizeof(std::uint32_t) != 0 ||
            block.template part<table_count_at, sizeof(std::uint32_t)>().template big_endian<std::uint32_t>() !=
                table_first_of<T, D>() + length / sizeof(std::uint32_t) - 1) [[unlikely]]
            return error::incorrect_type;
        if (*end < directory_at<T, D>() || !detail::validity::bytes_fit(length, *end - directory_at<T, D>())) [[unlikely]]
            return error::too_little_data;
        detail::directory const dir{at, length / sizeof(std::uint32_t) - 1, *end};
        std::size_t const items = at + sizeof(std::uint32_t) * dir.count;
        if (!rump_valid<T>(message, work, *end)) [[unlikely]]
            return error::incorrect_type;
        if ((dir.count == 0 ? *end : directory_entry(message, work, dir, 0)) != items) [[unlikely]]
            return error::syntax_error;
        return error{};
    }

    static consteval std::size_t count_index_arguments(std::string_view const path)
    {
        constexpr std::string_view index_argument_mark = "[]";
        if (path.empty())
            return 0;
        return static_cast<std::size_t>(std::ranges::distance(path | std::views::split(index_argument_mark))) - 1;
    }

    template <fixed_string Path>
    static consteval std::size_t index_arguments()
    {
        return count_index_arguments(Path.view());
    }

    template <fixed_string Path, std::size_t At>
    static consteval std::size_t index_argument()
    {
        return index_arguments<Path>() - count_index_arguments(std::string_view(std::span(Path.view()).subspan(At)));
    }

    template <class T, fixed_string Path, std::size_t At, class Indexes>
    static constexpr std::size_t index_selected(Indexes const &indexes)
    {
        constexpr std::string_view path = Path.view();
        constexpr std::size_t close = index_end(path, At);
        if constexpr (close == At + 1)
            return std::get<index_argument<Path, At>()>(indexes);
        else
            return index_of<T>(std::string_view(std::span(path).subspan(At + 1, close - At - 1)));
    }

    template <class T, fixed_string Path, std::size_t At>
    static consteval bool path_valid()
    {
        using U = std::remove_cv_t<T>;
        constexpr std::string_view path = Path.view();
        if constexpr (At == path.size()) {
            if constexpr (is_optional<U>)
                return path_valid<typename U::value_type, Path, At>();
            else
                return true;
        } else if constexpr (path[At] == '.') {
            if constexpr (!has_describe_members<U> || requires { fixed_length<U>::value; } || is_optional<U>) {
                return false;
            } else {
                constexpr std::size_t end = step_end(path, At);
                constexpr std::size_t m = member_named<U>(std::string_view(std::span(path).subspan(At + 1, end - At - 1)));
                if constexpr (m == describe::members_count<U>)
                    return false;
                else
                    return path_valid<describe::member_t<U, m>, Path, end>();
            }
        } else if constexpr (path[At] == '[' && index_end(path, At) < path.size()) {
            constexpr std::size_t close = index_end(path, At);
            if constexpr (is_byte_range<U>) {
                if constexpr (close + 1 != path.size())
                    return false;
                else if constexpr (requires { fixed_length<U>::value; })
                    return close == At + 1 ||
                           index_of<T>(std::string_view(std::span(path).subspan(At + 1, close - At - 1))) < fixed_length<U>::value;
                else
                    return true;
            } else if constexpr (is_fixed_string<U> || is_text_range<U> || is_map<U> || is_optional<U>) {
                return false;
            } else if constexpr (requires { fixed_length<U>::value; }) {
                if constexpr (close != At + 1 && index_of<T>(std::string_view(std::span(path).subspan(At + 1, close - At - 1))) >= fixed_length<U>::value)
                    return false;
                else
                    return path_valid<typename fixed_length<U>::element, Path, close + 1>();
            } else if constexpr (std::ranges::sized_range<U>) {
                return path_valid<std::ranges::range_value_t<U>, Path, close + 1>();
            } else {
                return false;
            }
        } else {
            return false;
        }
    }

    template <class Root, class T, fixed_string Path, std::size_t At, bool Verified = true>
    static consteval auto path_result()
    {
        using U = std::remove_cv_t<T>;
        constexpr std::string_view path = Path.view();
        if constexpr (At == path.size()) {
            if constexpr (is_optional<U>)
                return std::type_identity<
                    std::optional<typename decltype(path_result<Root, typename U::value_type, Path, At, Verified>())::type>>{};
            else if constexpr (is_fixed_string<U> || is_text_range<U> || is_byte_range<U>)
                return std::type_identity<std::string_view>{};
            else if constexpr ((std::is_class_v<U> || std::is_array_v<U>) && !is_wide_integer<U>)
                return std::type_identity<typename cbor::schema<Root>::template accessor<U, Verified>>{};
            else
                return std::type_identity<U>{};
        } else if constexpr (path[At] == '.') {
            constexpr std::size_t end = step_end(path, At);
            constexpr std::size_t m = member_named<U>(std::string_view(std::span(path).subspan(At + 1, end - At - 1)));
            return path_result<Root, describe::member_t<U, m>, Path, end, Verified>();
        } else {
            constexpr std::size_t close = index_end(path, At);
            if constexpr (is_byte_range<U>)
                return std::type_identity<std::remove_cv_t<std::ranges::range_value_t<U>>>{};
            else if constexpr (requires { fixed_length<U>::value; })
                return path_result<Root, typename fixed_length<U>::element, Path, close + 1, Verified>();
            else if constexpr (is_fixed_vector<U>)
                return fixed_path_result<Root, std::remove_cv_t<std::ranges::range_value_t<U>>, Path, close + 1, Verified>();
            else
                return path_result<Root, std::ranges::range_value_t<U>, Path, close + 1, Verified>();
        }
    }

    template <class Root, class S, fixed_string Path, std::size_t At, bool Verified = true>
    static consteval auto fixed_path_result()
    {
        constexpr std::string_view path = Path.view();
        if constexpr (At == path.size()) {
            return std::type_identity<typename cbor::schema<Root>::template accessor<fixed_element<S>, Verified>>{};
        } else {
            constexpr std::size_t end = step_end(path, At);
            constexpr std::size_t m = member_named<S>(std::string_view(std::span(path).subspan(At + 1, end - At - 1)));
            using M = describe::member_t<S, m>;
            if constexpr (fixed_struct_valid<M>()) {
                return fixed_path_result<Root, M, Path, end, Verified>();
            } else if constexpr (is_fixed_leaf<M>) {
                return std::type_identity<M>{};
            } else {
                static_assert(end < path.size(), "a path into an element of a fixed-size vector ends at a number");
                return std::type_identity<std::remove_cv_t<typename fixed_length<M>::element>>{};
            }
        }
    }

    template <class Root, class S, fixed_string Path, std::size_t At, bool Verified = true>
    CBOR_ALWAYS_INLINE static auto walk_fixed(std::string_view const encoded, std::span<char const, fixed_width<S>()> const element,
                                              detail::directory const floor,
                                              std::array<std::size_t, index_arguments<Path>()> const &indexes)
        -> std::expected<typename decltype(fixed_path_result<Root, S, Path, At, Verified>())::type, error>
    {
        constexpr std::string_view path = Path.view();
        if constexpr (At == path.size()) {
            return typename cbor::schema<Root>::template accessor<fixed_element<S>, Verified>(encoded, element, floor);
        } else {
            constexpr std::size_t end = step_end(path, At);
            constexpr std::size_t m = member_named<S>(std::string_view(std::span(path).subspan(At + 1, end - At - 1)));
            using M = describe::member_t<S, m>;
            auto const member = element.template subspan<fixed_offset<S, m>(), fixed_width<M>()>();
            if constexpr (fixed_struct_valid<M>()) {
                return walk_fixed<Root, M, Path, end, Verified>(encoded, member, floor, indexes);
            } else if constexpr (is_fixed_leaf<M>) {
                return read_fixed_leaf<M, Verified>(member.template first<sizeof(fixed_leaf_t<M>)>());
            } else {
                using L = std::remove_cv_t<typename fixed_length<M>::element>;
                std::size_t const j = index_selected<S, Path, end>(indexes);
                auto const position = detail::validity::check_index(j, fixed_length<M>::value);
                if (!position) [[unlikely]]
                    return std::unexpected(position.error());
                return read_fixed_leaf<L, Verified>(
                    detail::validity::element_span(member, *position, sizeof(fixed_leaf_t<L>))
                        .template first<sizeof(fixed_leaf_t<L>)>());
            }
        }
    }

    CBOR_ALWAYS_INLINE static std::span<char const> list_span(std::string_view const encoded, reference const r,
                                                              std::size_t const stride)
    {
        return std::span<char const>(encoded).subspan(r.data).first(r.length * stride);
    }

    template <class E>
    CBOR_ALWAYS_INLINE static std::expected<E, error> typed_array_element_at(std::span<char const> const list,
                                                                             std::uint64_t const length, std::size_t const i)
    {
        auto const position = detail::validity::check_index(i, length);
        if (!position) [[unlikely]]
            return std::unexpected(position.error());
        return read_typed_array_element<E>(
            detail::validity::element_span(list, *position, sizeof(E)).template first<sizeof(E)>());
    }

    template <class Root, class S, bool Verified>
    CBOR_ALWAYS_INLINE static std::expected<typename cbor::schema<Root>::template accessor<fixed_element<S>, Verified>, error>
    fixed_element_at(std::shared_ptr<void const> const &owner, std::string_view const encoded, std::span<char const> const list,
                     std::uint64_t const length, std::size_t const i, detail::directory const dir)
    {
        auto const position = detail::validity::check_index(i, length);
        if (!position) [[unlikely]]
            return std::unexpected(position.error());
        typename cbor::schema<Root>::template accessor<fixed_element<S>, Verified> element(
            encoded,
            detail::validity::element_span(list, *position, fixed_width<S>())
                .template first<fixed_width<S>()>(),
            dir);
        element.owner = owner;
        return element;
    }

    template <class Root, class E, bool Verified>
    CBOR_ALWAYS_INLINE static std::expected<typename cbor::schema<Root>::template accessor<E, Verified>, error>
    record_element_at(std::shared_ptr<void const> const &owner, std::string_view const encoded, std::span<char const> const list,
                      std::uint64_t const length, std::size_t const i, detail::directory const dir)
    {
        auto const position = detail::validity::check_index(i, length);
        if (!position) [[unlikely]]
            return std::unexpected(position.error());
        return typename cbor::schema<Root>::template accessor<E, Verified>(
            owner, encoded,
            detail::validity::element_span(list, *position, fixed_size<E, Root>())
                .template first<fixed_size<E, Root>()>(),
            dir);
    }

    template <class Root, class U, bool Verified>
    static consteval auto list_iterator_result()
    {
        if constexpr (is_fixed_vector<U>) {
            using S = std::remove_cv_t<std::ranges::range_value_t<U>>;
            return std::type_identity<detail::indexing_iterator<typename cbor::schema<Root>::template accessor<fixed_element<S>, Verified>,
                                                                detail::directory, &fixed_element_at<Root, S, Verified>>>{};
        } else if constexpr (is_record_list<U>) {
            using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
            return std::type_identity<detail::indexing_iterator<typename cbor::schema<Root>::template accessor<E, Verified>,
                                                                detail::directory, &record_element_at<Root, E, Verified>>>{};
        } else {
            return std::type_identity<void>{};
        }
    }

    template <class Root, class E, fixed_string Path, std::size_t At, bool Verified>
    CBOR_ALWAYS_INLINE static auto walk_record(std::string_view const encoded, std::span<char const, fixed_size<E, Root>()> const record,
                                               detail::directory const floor,
                                               std::array<std::size_t, index_arguments<Path>()> const &indexes)
        -> std::expected<typename decltype(path_result<Root, E, Path, At, Verified>())::type, error>
    {
        auto const base = record_base<Root, E, Verified>(record);
        if (!base) [[unlikely]]
            return std::unexpected(base.error());
        return walk_path<Root, E, Path, At, Verified, false>(encoded, record, floor, *base, indexes);
    }

    template <class Root, class T, fixed_string Path, std::size_t At, bool Verified = true, bool InRoot = false>
    CBOR_ALWAYS_INLINE static auto
    walk_path(std::string_view const encoded, std::span<char const, fixed_size<T, Root>()> const field,
              detail::directory const floor, std::size_t const base,
              std::array<std::size_t, index_arguments<Path>()> const &indexes)
        -> std::expected<typename decltype(path_result<Root, T, Path, At, Verified>())::type, error>
    {
        using U = std::remove_cv_t<T>;
        constexpr std::string_view path = Path.view();
        if constexpr (At == path.size()) {
            if constexpr (is_fixed_string<U>) {
                constexpr std::size_t n = fixed_length<U>::value;
                if constexpr (Verified)
                    if (!fixed_length_head_valid<Root, U>(field)) [[unlikely]]
                        return std::unexpected(error_of_refused_field(field));
                return std::string_view(field.template last<n>());
            } else if constexpr (is_inline_optional<U>) {
                using E = typename U::value_type;
                using X = typename decltype(path_result<Root, E, Path, At, Verified>())::type;
                if constexpr (Verified)
                    if (!presence_head_valid<Root, U>(field)) [[unlikely]]
                        return std::unexpected(error_of_refused_field(field));
                if (field.template subspan<1, 1>().front() !=
                    detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::true_value)))
                    return std::optional<X>{};
                auto const x = walk_path<Root, E, Path, At, Verified, InRoot>(
                    encoded, field.template subspan<inline_optional_head, fixed_size<E, Root>()>(), floor, base,
                    indexes);
                if (!x) [[unlikely]]
                    return std::unexpected(x.error());
                return std::optional<X>{*x};
            } else if constexpr (is_optional<U>) {
                using E = typename U::value_type;
                auto const r = read_reference<Root, major_type::array, void, Verified, InRoot>(encoded, field, floor, base,
                                                                                         fixed_size<E, Root>());
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                if (r->length > 1) [[unlikely]]
                    return std::unexpected(error::syntax_error);
                using X = typename decltype(path_result<Root, E, Path, At, Verified>())::type;
                if (r->length == 0)
                    return std::optional<X>{};
                auto const x = walk_record<Root, E, Path, At, Verified>(
                    encoded, std::span<char const>(encoded).subspan(r->data).template first<fixed_size<E, Root>()>(), floor,
                    indexes);
                if (!x) [[unlikely]]
                    return std::unexpected(x.error());
                return std::optional<X>{*x};
            } else if constexpr (is_text_range<U> || is_byte_range<U>) {
                constexpr major_type major = is_text_range<U> ? major_type::text_string : major_type::byte_string;
                auto const r = read_reference<Root, major, void, Verified, InRoot>(encoded, field, floor, base, 1);
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                return std::string_view(std::span(encoded).subspan(r->data, r->length));
            } else if constexpr (is_map<U>) {
                auto const r = read_reference<Root, major_type::map, void, Verified, InRoot>(
                    encoded, field, floor, base,
                    fixed_size<typename U::key_type, Root>() + fixed_size<typename U::mapped_type, Root>());
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                return typename cbor::schema<Root>::template accessor<U, Verified>(encoded, field, floor, *r);
            } else if constexpr (is_typed_array<U>) {
                using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
                auto const r = read_reference<Root, major_type::array, E, Verified, InRoot>(encoded, field, floor, base, sizeof(E));
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                return typename cbor::schema<Root>::template accessor<U, Verified>(encoded, field, floor, *r);
            } else if constexpr (is_fixed_vector<U>) {
                using S = std::remove_cv_t<std::ranges::range_value_t<U>>;
                auto const r =
                    read_reference<Root, major_type::array, S, Verified, InRoot>(encoded, field, floor, base, fixed_width<S>());
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                return typename cbor::schema<Root>::template accessor<U, Verified>(encoded, field, floor, *r);
            } else if constexpr (is_list<U>) {
                auto const r = read_reference<Root, major_type::array, void, Verified, InRoot>(
                    encoded, field, floor, base, fixed_size<std::ranges::range_value_t<U>, Root>());
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                return typename cbor::schema<Root>::template accessor<U, Verified>(encoded, field, floor, *r);
            } else if constexpr (detail::is_std_variant<U>) {
                auto const r = read_variant_reference<Root, U, Verified, InRoot>(encoded, field, floor, base);
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                return typename cbor::schema<Root>::template accessor<U, Verified>(encoded, *r, floor);
            } else if constexpr ((std::is_class_v<U> || std::is_array_v<U>) && !is_wide_integer<U>) {
                return typename cbor::schema<Root>::template accessor<U, Verified>(encoded, field, floor);
            } else {
                if constexpr (Verified)
                    if (!fixed_head_valid<U>(field)) [[unlikely]]
                        return std::unexpected(error_of_refused_field(field));
                return read_fixed_value<U>(field);
            }
        } else if constexpr (path[At] == '.') {
            constexpr std::size_t end = step_end(path, At);
            constexpr std::size_t m = member_named<U>(std::string_view(std::span(path).subspan(At + 1, end - At - 1)));
            using M = describe::member_t<U, m>;
            return walk_path<Root, M, Path, end, Verified, InRoot>(
                encoded, field.template subspan<member_offset<U, m, Root>(), fixed_size<M, Root>()>(), floor,
                base + reference_offset<U, m>(), indexes);
        } else if constexpr (is_byte_range<U>) {
            using B = std::remove_cv_t<std::ranges::range_value_t<U>>;
            std::size_t const i = index_selected<T, Path, At>(indexes);
            if constexpr (requires { fixed_length<U>::value; }) {
                constexpr std::size_t n = fixed_length<U>::value;
                if constexpr (Verified)
                    if (!fixed_length_head_valid<Root, U>(field)) [[unlikely]]
                        return std::unexpected(error_of_refused_field(field));
                auto const position = detail::validity::check_index(i, n);
                if (!position) [[unlikely]]
                    return std::unexpected(position.error());
                return std::bit_cast<B>(
                    detail::validity::element_span(field.template last<n>(), *position, 1).front());
            } else {
                auto const r = read_reference<Root, major_type::byte_string, void, Verified, InRoot>(encoded, field, floor, base, 1);
                if (!r) [[unlikely]]
                    return std::unexpected(r.error());
                auto const position = detail::validity::check_index(i, r->length);
                if (!position) [[unlikely]]
                    return std::unexpected(position.error());
                return std::bit_cast<B>(
                    detail::validity::element_span(list_span(encoded, *r, 1), *position, 1).front());
            }
        } else {
            constexpr std::size_t close = index_end(path, At);
            if constexpr (requires { fixed_length<U>::value; }) {
                using E = typename fixed_length<U>::element;
                constexpr std::size_t n = fixed_length<U>::value;
                constexpr std::size_t head = detail::heads::head_size(n);
                static_assert(zero_initialized<Root, U>().size() >= head, "The zero-initialized encoding must hold the whole head.");
                static_assert(detail::validity::checked_mul(n, fixed_size<E, Root>())
                                      .and_then([](std::size_t const elements) {
                                          return detail::validity::checked_add(head, elements);
                                      })
                                      .value_or(std::numeric_limits<std::size_t>::max()) <=
                                  fixed_size<U, Root>(),
                              "The elements must lie inside the field.");
                if constexpr (Verified)
                    if (!fixed_length_head_valid<Root, U>(field)) [[unlikely]]
                        return std::unexpected(error_of_refused_field(field));
                auto const elements = field.template subspan<head, n * fixed_size<E, Root>()>();
                if constexpr (close == At + 1) {
                    auto const position =
                        detail::validity::check_index(std::get<index_argument<Path, At>()>(indexes), n);
                    if (!position) [[unlikely]]
                        return std::unexpected(position.error());
                    return walk_path<Root, E, Path, close + 1, Verified, InRoot>(
                        encoded,
                        detail::validity::element_span(elements, *position, fixed_size<E, Root>())
                            .template first<fixed_size<E, Root>()>(),
                        floor, base + std::to_underlying(*position) * reference_count<E>(), indexes);
                } else {
                    constexpr detail::validity::index position =
                        detail::validity::check_index(
                            index_of<T>(std::string_view(std::span(path).subspan(At + 1, close - At - 1))), n)
                            .value();
                    return walk_path<Root, E, Path, close + 1, Verified, InRoot>(
                        encoded,
                        detail::validity::element_span(elements, position, fixed_size<E, Root>())
                            .template first<fixed_size<E, Root>()>(),
                        floor, base + std::to_underlying(position) * reference_count<E>(), indexes);
                }
            } else {
                using E = std::ranges::range_value_t<U>;
                std::size_t const i = index_selected<T, Path, At>(indexes);
                if constexpr (is_typed_array<U>) {
                    using F = std::remove_cv_t<E>;
                    auto const r =
                        read_reference<Root, major_type::array, F, Verified, InRoot>(encoded, field, floor, base, sizeof(F));
                    if (!r) [[unlikely]]
                        return std::unexpected(r.error());
                    return typed_array_element_at<F>(list_span(encoded, *r, sizeof(F)), r->length, i);
                } else if constexpr (is_fixed_vector<U>) {
                    using S = std::remove_cv_t<E>;
                    auto const r =
                        read_reference<Root, major_type::array, S, Verified, InRoot>(encoded, field, floor, base, fixed_width<S>());
                    if (!r) [[unlikely]]
                        return std::unexpected(r.error());
                    auto const position = detail::validity::check_index(i, r->length);
                    if (!position) [[unlikely]]
                        return std::unexpected(position.error());
                    return walk_fixed<Root, S, Path, close + 1, Verified>(
                        encoded,
                        detail::validity::element_span(list_span(encoded, *r, fixed_width<S>()), *position,
                                                       fixed_width<S>())
                            .template first<fixed_width<S>()>(),
                        floor, indexes);
                } else {
                    auto const r = read_reference<Root, major_type::array, void, Verified, InRoot>(encoded, field, floor, base,
                                                                                             fixed_size<E, Root>());
                    if (!r) [[unlikely]]
                        return std::unexpected(r.error());
                    auto const position = detail::validity::check_index(i, r->length);
                    if (!position) [[unlikely]]
                        return std::unexpected(position.error());
                    return walk_record<Root, E, Path, close + 1, Verified>(
                        encoded,
                        detail::validity::element_span(list_span(encoded, *r, fixed_size<E, Root>()),
                                                       *position, fixed_size<E, Root>())
                            .template first<fixed_size<E, Root>()>(),
                        floor, indexes);
                }
            }
        }
    }

    template <bool Verified>
    struct decode_cursor {
        cursor const &message;
        budget &work;
        detail::directory dir;
        std::size_t index;

        template <class Root, class E>
        [[gnu::always_inline]] std::size_t enter()
        {
            std::size_t const base = index;
            index += reference_count<E>();
            return base;
        }

        template <class Root, major_type Major, class E = void>
        [[nodiscard, gnu::always_inline]] element_bytes take_reference(fixed<dynamic_type_sizes> const field,
                                                                  std::size_t const j, std::size_t const element)
        {
            return read_reference<Root, Major, E, Verified, false>(message, work, field, dir, j, element);
        }

        template <class U>
        static void assign_string(U &out, std::string_view const part)
        {
            if constexpr (std::same_as<std::remove_cv_t<std::ranges::range_value_t<U>>, std::byte>) {
                auto const raw = std::as_bytes(std::span(part));
                if constexpr (std::ranges::view<U>)
                    out = U(raw.begin(), raw.end());
                else
                    out.assign(raw.begin(), raw.end());
            } else if constexpr (std::ranges::view<U>) {
                out = U(part.begin(), part.end());
            } else {
                out.assign(part.begin(), part.end());
            }
        }

        template <class Root, class V, std::size_t K>
        [[nodiscard]] error read_alternative(V &out, cursor bytes_of_alternative)
        {
            using A = std::variant_alternative_t<K, V>;
            if constexpr (is_string_alternative<A>) {
                std::size_t const size = bytes_of_alternative.left();
                assign_string(out.template emplace<K>(), std::move(bytes_of_alternative).take(size).value.text());
                return error{};
            } else if constexpr (is_value_alternative<A>) {
                auto [rest, field] = std::move(bytes_of_alternative).template take<fixed_size<A, A>()>();
                if (!rest) [[unlikely]]
                    return rest.kind();
                out.template emplace<K>(read_fixed_value<A>(field));
                return error{};
            } else {
                auto [rest, record] = std::move(bytes_of_alternative).template take<fixed_size<A, Root>()>();
                if (!rest) [[unlikely]]
                    return rest.kind();
                if constexpr (std::is_default_constructible_v<A>) {
                    return read_value<Root>(out.template emplace<K>(), record, enter<Root, A>());
                } else {
                    std::optional<A> made;
                    if (error const refused = read_constructed<Root, A>(made, make_arguments<A>(), record, enter<Root, A>());
                        refused != error{}) [[unlikely]]
                        return refused;
                    out.template emplace<K>(std::move(*made));
                    return error{};
                }
            }
        }

        template <class Root, class T>
        [[nodiscard]] error read_value(T &out, fixed<fixed_size<T, Root>()> const field, std::size_t const base)
        {
            using U = std::remove_cv_t<T>;
            constexpr std::size_t size_of_field = fixed_size<T, Root>();
            if constexpr (has_describe_members<U>) {
                if constexpr (Verified)
                    if (!class_tag_valid<Root, U>(field)) [[unlikely]]
                        return error_of_refused_field(field.again(work));
                error refused{};
                for_each_field<U>([&] CBOR_ALWAYS_INLINE(auto i) {
                    constexpr std::size_t I = decltype(i)::value;
                    using M = describe::member_t<U, I>;
                    if (refused == error{})
                        refused = read_value<Root>(describe::get<I>(out),
                                                   field.template part<member_offset<U, I, Root>(), fixed_size<M, Root>()>(),
                                                   base + reference_offset<U, I>());
                });
                return refused;
            } else if constexpr (detail::is_std_variant<U>) {
                alternative_bytes read = read_variant_reference<Root, U, Verified, false>(message, work, field, dir, base);
                if (!read.bytes) [[unlikely]]
                    return read.bytes.kind();
                if (!detail::validity::check_recursion_limit() || !work.descend()) [[unlikely]]
                    return error::nesting_depth_exceeded;
                error refused{};
                [&]<std::size_t... K>(std::index_sequence<K...>) {
                    ((read.index == K
                          ? static_cast<void>(refused = read_alternative<Root, U, K>(out, std::move(read.bytes)))
                          : void()),
                     ...);
                }(std::make_index_sequence<std::variant_size_v<U>>{});
                work.ascend();
                return refused;
            } else if constexpr (is_fixed_string<U>) {
                if constexpr (Verified)
                    if (!fixed_length_head_valid<Root, U>(field)) [[unlikely]]
                        return error_of_refused_field(field.again(work));
                constexpr std::size_t length = fixed_length<U>::value;
                cursor text = field.template part<size_of_field - length, length>().again(work);
                for (auto &character : std::span(out)) {
                    auto [rest, one] = std::move(text).template take<1>();
                    character = static_cast<typename fixed_length<U>::element>(std::to_integer<char>(one.template byte<0>()));
                    text = std::move(rest);
                }
                return error{};
            } else if constexpr (requires { fixed_length<U>::value; }) {
                using E = typename fixed_length<U>::element;
                constexpr std::size_t n = fixed_length<U>::value;
                if constexpr (Verified)
                    if (!fixed_length_head_valid<Root, U>(field)) [[unlikely]]
                        return error_of_refused_field(field.again(work));
                error refused{};
                auto const all = field.template part<detail::heads::head_size(n), n * fixed_size<E, Root>()>();
                auto const read_element = [&]<std::size_t I>() {
                    return read_value<Root>(std::span(out).template subspan<I, 1>().front(),
                                            all.template part<I * fixed_size<E, Root>(), fixed_size<E, Root>()>(),
                                            base + I * reference_count<E>());
                };
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    ((refused = refused == error{} ? read_element.template operator()<I>() : refused), ...);
                }(std::make_index_sequence<n>{});
                return refused;
            } else if constexpr (is_inline_optional<U>) {
                using E = typename U::value_type;
                auto const inner = field.template part<inline_optional_head, fixed_size<E, Root>()>();
                if constexpr (Verified)
                    if (!presence_head_valid<Root, U>(field)) [[unlikely]]
                        return error_of_refused_field(field.again(work));
                if (std::to_integer<char>(field.template byte<1>()) !=
                    detail::heads::initial_byte(major_type::simple, std::to_underlying(simple_value::true_value))) {
                    out.reset();
                    if constexpr (Verified)
                        return undefined_items_valid<Root>(message, work, dir, base, reference_count<E>());
                    return error{};
                }
                if constexpr (std::is_default_constructible_v<E>) {
                    return read_value<Root>(out.emplace(), inner, base);
                } else {
                    return read_constructed<Root, E>(out, make_arguments<E>(), inner, base);
                }
            } else if constexpr (is_optional<U>) {
                using E = typename U::value_type;
                element_bytes r = take_reference<Root, major_type::array>(field, base, fixed_size<E, Root>());
                if (!r.bytes) [[unlikely]]
                    return r.bytes.kind();
                if (r.count > 1) [[unlikely]]
                    return error::syntax_error;
                if (r.count == 0) {
                    out.reset();
                    return error{};
                }
                if (!detail::validity::check_recursion_limit() || !work.descend()) [[unlikely]]
                    return error::nesting_depth_exceeded;
                auto const inner = std::move(r.bytes).template take<fixed_size<E, Root>()>().value;
                std::size_t const inner_base = enter<Root, E>();
                error refused{};
                if constexpr (std::is_default_constructible_v<E>) {
                    E element{};
                    refused = read_value<Root>(element, inner, inner_base);
                    if (refused == error{})
                        out = std::move(element);
                } else {
                    refused = read_constructed<Root, E>(out, make_arguments<E>(), inner, inner_base);
                }
                work.ascend();
                return refused;
            } else if constexpr (is_text_range<U> || is_byte_range<U>) {
                element_bytes r =
                    take_reference<Root, is_text_range<U> ? major_type::text_string : major_type::byte_string>(field, base, 1);
                if (!r.bytes) [[unlikely]]
                    return r.bytes.kind();
                assign_string(out, std::move(r.bytes).take(r.count).value.text());
                return error{};
            } else if constexpr (is_map<U>) {
                using K = typename U::key_type;
                using V = typename U::mapped_type;
                constexpr std::size_t pair = fixed_size<K, Root>() + fixed_size<V, Root>();
                element_bytes r = take_reference<Root, major_type::map>(field, base, pair);
                if (!r.bytes) [[unlikely]]
                    return r.bytes.kind();
                if (!detail::validity::check_recursion_limit() || !work.descend()) [[unlikely]]
                    return error::nesting_depth_exceeded;
                out.clear();
                error refused{};
                for (std::size_t i = 0; i < r.count && refused == error{}; ++i) {
                    auto [rest, entry] = std::move(r.bytes).template take<pair>();
                    r.bytes = std::move(rest);
                    auto const key_field = entry.template part<0, fixed_size<K, Root>()>();
                    auto const value_field = entry.template part<fixed_size<K, Root>(), fixed_size<V, Root>()>();
                    if constexpr (std::is_default_constructible_v<K> && std::is_default_constructible_v<V>) {
                        K key = make_element<K>(out);
                        V value = make_element<V>(out);
                        refused = read_value<Root>(key, key_field, enter<Root, K>());
                        if (refused == error{})
                            refused = read_value<Root>(value, value_field, enter<Root, V>());
                        if (refused == error{})
                            out.try_emplace(std::move(key), std::move(value));
                    } else {
                        std::optional<K> key;
                        std::optional<V> value;
                        refused = read_element<Root, K>(key, out, key_field, enter<Root, K>());
                        if (refused == error{})
                            refused = read_element<Root, V>(value, out, value_field, enter<Root, V>());
                        if (refused == error{})
                            out.try_emplace(std::move(*key), std::move(*value));
                    }
                }
                work.ascend();
                return refused;
            } else if constexpr (is_typed_array<U>) {
                using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
                element_bytes r = take_reference<Root, major_type::array, E>(field, base, sizeof(E));
                if (!r.bytes) [[unlikely]]
                    return r.bytes.kind();
                if (!detail::validity::check_recursion_limit()) [[unlikely]]
                    return error::nesting_depth_exceeded;
                out.clear();
                if constexpr (requires { out.reserve(r.count); })
                    out.reserve(r.count);
                for (std::size_t i = 0; i < r.count; ++i) {
                    auto [rest, block] = std::move(r.bytes).template take<sizeof(E)>();
                    out.push_back(block.template little_endian<E>());
                    r.bytes = std::move(rest);
                }
                return error{};
            } else if constexpr (is_fixed_vector<U>) {
                using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
                constexpr std::size_t width = fixed_width<E>();
                element_bytes r = take_reference<Root, major_type::array, E>(field, base, width);
                if (!r.bytes) [[unlikely]]
                    return r.bytes.kind();
                if (!detail::validity::check_recursion_limit()) [[unlikely]]
                    return error::nesting_depth_exceeded;
                out.clear();
                out.reserve(r.count);
                for (std::size_t i = 0; i < r.count; ++i) {
                    auto [rest, block] = std::move(r.bytes).template take<width>();
                    r.bytes = std::move(rest);
                    E element = make_element<E>(out);
                    if (error const refused = read_fixed_struct<E>(element, block); refused != error{}) [[unlikely]]
                        return refused;
                    out.push_back(std::move(element));
                }
                return error{};
            } else if constexpr (std::ranges::sized_range<U>) {
                using E = std::ranges::range_value_t<U>;
                element_bytes r = take_reference<Root, major_type::array>(field, base, fixed_size<E, Root>());
                if (!r.bytes) [[unlikely]]
                    return r.bytes.kind();
                if (!detail::validity::check_recursion_limit() || !work.descend()) [[unlikely]]
                    return error::nesting_depth_exceeded;
                out.clear();
                out.reserve(r.count);
                error refused{};
                for (std::size_t i = 0; i < r.count && refused == error{}; ++i) {
                    auto [rest, entry] = std::move(r.bytes).template take<fixed_size<E, Root>()>();
                    r.bytes = std::move(rest);
                    if constexpr (std::is_default_constructible_v<E>) {
                        E element = make_element<E>(out);
                        refused = read_value<Root>(element, entry, enter<Root, E>());
                        if (refused == error{})
                            out.push_back(std::move(element));
                    } else {
                        std::optional<E> element;
                        refused = read_constructed<Root, E>(element, make_arguments<E>(out), entry, enter<Root, E>());
                        if (refused == error{})
                            out.push_back(std::move(*element));
                    }
                }
                work.ascend();
                return refused;
            } else {
                if constexpr (Verified)
                    if (!fixed_head_valid<U>(field)) [[unlikely]]
                        return error_of_refused_field(field.again(work));
                out = read_fixed_value<U>(field);
                return error{};
            }
        }

        template <class Root, class U, class Made, class Arguments>
        [[nodiscard]] error read_constructed(Made &out, Arguments arguments, fixed<fixed_size<U, Root>()> const field,
                                             std::size_t const base)
        {
            if constexpr (Verified)
                if (!class_tag_valid<Root, U>(field)) [[unlikely]]
                    return error_of_refused_field(field.again(work));
            error refused{};
            for_each_field<U>([&](auto i) {
                constexpr std::size_t I = decltype(i)::value;
                using M = describe::member_t<U, I>;
                if (refused == error{})
                    refused = read_value<Root>(std::get<I>(arguments),
                                               field.template part<member_offset<U, I, Root>(), fixed_size<M, Root>()>(),
                                               base + reference_offset<U, I>());
            });
            if (refused != error{}) [[unlikely]]
                return refused;
            out.emplace(std::make_from_tuple<U>(std::move(arguments)));
            return error{};
        }

        template <class Root, class E, class Container>
        [[nodiscard]] error read_element(std::optional<E> &out, Container const &container,
                                         fixed<fixed_size<E, Root>()> const field, std::size_t const base)
        {
            if constexpr (std::is_default_constructible_v<E>) {
                return read_value<Root>(out.emplace(make_element<E>(container)), field, base);
            } else {
                return read_constructed<Root, E>(out, make_arguments<E>(container), field, base);
            }
        }

        template <class S>
        [[nodiscard]] static error read_fixed_struct(S &out, fixed<fixed_width<S>()> const in)
        {
            error refused{};
            for_each_field<S>([&] CBOR_ALWAYS_INLINE(auto i) {
                constexpr std::size_t I = decltype(i)::value;
                using M = describe::member_t<S, I>;
                constexpr std::size_t at = fixed_offset<S, I>();
                if (refused == error{}) {
                    if constexpr (is_fixed_leaf<M>) {
                        auto const v = read_fixed_leaf<M, Verified>(in.template part<at, sizeof(fixed_leaf_t<M>)>());
                        if (v)
                            describe::get<I>(out) = *v;
                        else [[unlikely]]
                            refused = v.error();
                    } else if constexpr (requires { fixed_length<M>::value; }) {
                        using L = std::remove_cv_t<typename fixed_length<M>::element>;
                        constexpr std::size_t leaf = sizeof(fixed_leaf_t<L>);
                        auto const read_leaf = [&]<std::size_t K>() {
                            auto const v = read_fixed_leaf<L, Verified>(in.template part<at + K * leaf, leaf>());
                            if (v)
                                std::span(describe::get<I>(out)).template subspan<K, 1>().front() = *v;
                            else [[unlikely]]
                                refused = v.error();
                        };
                        [&]<std::size_t... K>(std::index_sequence<K...>) {
                            ((refused == error{} ? read_leaf.template operator()<K>() : void()), ...);
                        }(std::make_index_sequence<fixed_length<M>::value>{});
                    } else {
                        refused = read_fixed_struct<M>(describe::get<I>(out), in.template part<at, fixed_width<M>()>());
                    }
                }
            });
            return refused;
        }
    };

    template <class T, bool Verified, description_place D, class Target>
    [[nodiscard]] static error read_root(Target &out, cursor const &message, budget &work)
    {
        if constexpr (Verified)
            if (error const refused = packing_valid<T, D>(message, work); refused != error{}) [[unlikely]]
                return refused;
        auto const dir = read_directory<T, D>(message);
        if (!dir) [[unlikely]]
            return dir.error();
        fixed<root_at<T, D>() + fixed_size<T, T>()> start;
        if (!message.peek(start)) [[unlikely]]
            return error::too_little_data;
        auto const field = start.template part<root_at<T, D>(), fixed_size<T, T>()>();
        if constexpr (Verified)
            if (!class_tag_valid<T, T>(field)) [[unlikely]]
                return error_of_refused_field(field.again(work));
        decode_cursor<Verified> c{message, work, *dir, reference_count<T>()};
        if constexpr (std::is_same_v<Target, T>) {
            if (error const refused = c.template read_value<T>(out, field, 0); refused != error{}) [[unlikely]]
                return refused;
        } else {
            if (error const refused = c.template read_constructed<T, T>(out, make_arguments<T>(), field, 0);
                refused != error{}) [[unlikely]]
                return refused;
        }
        if constexpr (Verified)
            if (c.index != dir->count) [[unlikely]]
                return error::syntax_error;
        return error{};
    }

    template <class>
    friend class cbor::schema;

    template <class>
    friend class cbor::static_dictionary;

    template <class T, description_place D>
    static std::expected<std::size_t, std::errc> encoded_size(second_item<T> const &second)
    {
        constexpr auto fixed_part = detail::validity::checked_add(directory_at<T, D>(), rump_of<T>().size());
        static_assert(fixed_part.has_value(), "The fixed part of an encoded item must fit in std::size_t.");
        constexpr std::size_t fixed = *fixed_part;
        if (second.overflow) [[unlikely]]
            return std::unexpected(std::errc::value_too_large);
        auto const directory = detail::validity::checked_add(second.items, 1uz).and_then([](std::size_t const entries) {
            return detail::validity::checked_mul(entries, sizeof(std::uint32_t));
        });
        if (!directory) [[unlikely]]
            return directory;
        auto const second_size = detail::validity::checked_add(*directory, second.bytes);
        if (!second_size) [[unlikely]]
            return second_size;
        auto const size = detail::validity::checked_add(fixed, *second_size);
        if (!size || !std::in_range<std::uint32_t>(*size)) [[unlikely]]
            return std::unexpected(std::errc::value_too_large);
        return size;
    }

    template <bool Exact, description_place D, class T>
    CBOR_ALWAYS_INLINE static std::expected<std::size_t, error> write_encoded(std::span<char> const encoded, T const &value,
                                                                           second_item<T> const &second)
    {
        static constexpr auto prefix = packing_prefix_of<T, D>();
        static constexpr auto rump = rump_of<T>();
        std::size_t const size = encoded.size() - (Exact ? 0 : detail::heads::head_padding);
        std::ranges::copy(prefix, encoded.template first<prefix.size()>().begin());
        detail::heads::write_u32(encoded, table_count_at, table_first_of<T, D>() + second.items);
        detail::heads::write_item_head(encoded, directory_head_at<T, D>(), major_type::byte_string,
                                       sizeof(std::uint32_t) * (second.items + 1));
        std::size_t const data = directory_at<T, D>() + sizeof(std::uint32_t) * (second.items + 1);
        detail::heads::write_u32(encoded, directory_at<T, D>(), size - rump.size());
        std::ranges::copy(rump, encoded.subspan(size - rump.size()).template first<rump.size()>().begin());
        auto const root = encoded.template subspan<root_at<T, D>(), fixed_size<T, T>()>();
        if (encode_record<T, T, Exact, D>(encoded, root, value, encode_cursor{data, 0}).depth != 0) [[unlikely]]
            return std::unexpected(error::nesting_depth_exceeded);
        return size;
    }

    template <class>
    friend class cbor::typed_array_view;

    template <bool>
    friend class detail::basic_generic;

    friend class detail::pfr;
};

}

/**
 * @brief A random access, sized range over an RFC 8746 typed array in the message.
 *
 * `accessor::view` makes it.
 * It holds the owner of the bytes.
 * Each element is a value of `E`, read from little endian, not a reference.
 * `begin` and `end` on a temporary do not compile.
 *
 * @code{.example}
 * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
 * call: auto const root = cbor::schema<car>::adopt(std::move(bytes))
 * result: accessor of a car
 * call: auto const track = root->view<"$.track">()
 * result: typed_array_view<double> of 3 elements: 1, 2, 3
 * call: std::accumulate(track->begin(), track->end(), 0.0)
 * result: 6
 * call: (*track)[1]
 * result: 2
 * call: track->at(2)
 * result: 3
 * call: auto const tail = track->last(2)
 * result: typed_array_view<double> of 2 elements: 2, 3
 * call: tail->front()
 * result: 2
 * call: auto const head = track->first(2)
 * result: typed_array_view<double> of 2 elements: 1, 2
 * call: head->size()
 * result: 2
 * call: (*track)[2]
 * result: 3
 * @endcode
 *
 * @retval at, first, last `index_out_of_bounds` as a value
 * @throws std::logic_error `operator[]` outside the view, or `front` and `back` on an empty view
 * @snippet doc_reference_schema.cpp typed_array_view
 * @see cbor::schema::accessor
 *
 * @ingroup schema
 */
template <class E>
class typed_array_view
{
    std::shared_ptr<void const> owner;
    std::span<char const> bytes;

    typed_array_view(std::shared_ptr<void const> o, std::span<char const> const b) : owner(std::move(o)), bytes(b)
    {
    }

    template <class>
    friend class schema;

public:
    typed_array_view(typed_array_view const &) = default;

    typed_array_view(typed_array_view &&other) noexcept
        : owner(std::move(other.owner)), bytes(std::exchange(other.bytes, std::span<char const>()))
    {
    }

    typed_array_view &operator=(typed_array_view const &) = default;

    typed_array_view &operator=(typed_array_view &&other) noexcept
    {
        owner = std::move(other.owner);
        bytes = std::exchange(other.bytes, std::span<char const>());
        return *this;
    }

    ~typed_array_view() = default;

    using iterator = detail::indexing_iterator<E, std::monostate, &detail::reflection::typed_array_element_at<E>>;

    /**
     * @brief Gives the count of the elements in the mapped bytes.
     */
    CBOR_ALWAYS_INLINE std::size_t size() const
    {
        return bytes.size() / sizeof(E);
    }

    CBOR_ALWAYS_INLINE bool empty() const
    {
        return bytes.empty();
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE iterator begin(this Self &&self)
    {
        return iterator(self.owner, std::string_view(), self.bytes, 0, self.size(), {});
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE iterator end(this Self &&self)
    {
        return iterator(self.owner, std::string_view(), self.bytes, self.size(), self.size(), {});
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE iterator cbegin(this Self &&self)
    {
        return self.begin();
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE iterator cend(this Self &&self)
    {
        return self.end();
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE std::reverse_iterator<iterator> rbegin(this Self &&self)
    {
        return std::reverse_iterator<iterator>(self.end());
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE std::reverse_iterator<iterator> rend(this Self &&self)
    {
        return std::reverse_iterator<iterator>(self.begin());
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE std::reverse_iterator<iterator> crbegin(this Self &&self)
    {
        return self.rbegin();
    }

    template <class Self>
        requires std::is_lvalue_reference_v<Self>
    CBOR_ALWAYS_INLINE std::reverse_iterator<iterator> crend(this Self &&self)
    {
        return self.rend();
    }

    CBOR_ALWAYS_INLINE E front() const
    {
        auto const element = detail::reflection::typed_array_element_at<E>(bytes, size(), 0);
        detail::validity::throw_logic_error_if(!element.has_value(),
                                               "cbor::typed_array_view::front: the view is empty");
        return *element;
    }

    CBOR_ALWAYS_INLINE E back() const
    {
        auto const element = detail::reflection::typed_array_element_at<E>(bytes, size(), size() - 1);
        detail::validity::throw_logic_error_if(!element.has_value(),
                                               "cbor::typed_array_view::back: the view is empty");
        return *element;
    }

    CBOR_ALWAYS_INLINE result<typed_array_view> first(std::size_t const n) const &
    {
        if (error const c = detail::validity::check_count(n, size()).error_or(error{}); c != error{})
            [[unlikely]]
            return result<typed_array_view>(std::unexpect, c);
        return result<typed_array_view>(typed_array_view(owner, bytes.first(n * sizeof(E))));
    }

    CBOR_ALWAYS_INLINE result<typed_array_view> first(std::size_t const n) &&
    {
        if (error const c = detail::validity::check_count(n, size()).error_or(error{}); c != error{})
            [[unlikely]]
            return result<typed_array_view>(std::unexpect, c);
        return result<typed_array_view>(
            typed_array_view(std::move(owner), std::exchange(bytes, std::span<char const>()).first(n * sizeof(E))));
    }

    CBOR_ALWAYS_INLINE result<typed_array_view> last(std::size_t const n) const &
    {
        if (error const c = detail::validity::check_count(n, size()).error_or(error{}); c != error{})
            [[unlikely]]
            return result<typed_array_view>(std::unexpect, c);
        return result<typed_array_view>(typed_array_view(owner, bytes.last(n * sizeof(E))));
    }

    CBOR_ALWAYS_INLINE result<typed_array_view> last(std::size_t const n) &&
    {
        if (error const c = detail::validity::check_count(n, size()).error_or(error{}); c != error{})
            [[unlikely]]
            return result<typed_array_view>(std::unexpect, c);
        return result<typed_array_view>(
            typed_array_view(std::move(owner), std::exchange(bytes, std::span<char const>()).last(n * sizeof(E))));
    }

    CBOR_ALWAYS_INLINE result<E> at(std::size_t const i) const
    {
        return result<E>(detail::reflection::typed_array_element_at<E>(bytes, size(), i));
    }

    CBOR_ALWAYS_INLINE E operator[](std::size_t const i) const
    {
        auto const element = detail::reflection::typed_array_element_at<E>(bytes, size(), i);
        detail::validity::throw_logic_error_if(
            !element.has_value(), "cbor::typed_array_view::operator[]: the index is outside of the view");
        return *element;
    }
};

template <class Root>
consteval bool tags_registered()
{
    std::vector<std::uint64_t> numbers;
    bool tagged = true;
    std::apply(
        [&]<class... U>(std::type_identity<U>...) {
            (
                [&] {
                    constexpr auto number = detail::reflection::tag_number_of<U>();
                    tagged = tagged && number.has_value();
                    if constexpr (number.has_value())
                        numbers.push_back(*number);
                }(),
                ...);
        },
        detail::reflection::packing_table_of<Root>{});
    if (!tagged)
        return false;
    std::ranges::sort(numbers);
    return std::ranges::adjacent_find(numbers) == std::ranges::end(numbers);
}

template <class T, class Root>
consteval std::size_t detail::reflection::fixed_size()
{
    using U = std::remove_cv_t<T>;
    constexpr std::size_t initial_byte_size = detail::heads::initial_byte_size;
    if constexpr (std::same_as<U, bool>)
        return initial_byte_size;
    else if constexpr (detail::reflection::has_fixed_underlying_type<U>)
        return fixed_size<std::underlying_type_t<U>, Root>();
#ifdef CBOR_HAS_INT128
    else if constexpr (std::same_as<U, int128> || std::same_as<U, uint128>)
        return detail::heads::head_size(std::to_underlying(rfc8949::tag_number::negative_bignum)) +
               detail::heads::head_size(sizeof(U)) + sizeof(U);
#endif
    else if constexpr (std::is_integral_v<U> && std::has_single_bit(sizeof(U)) && sizeof(U) <= sizeof(std::uint64_t))
        return initial_byte_size + sizeof(U);
    else if constexpr (std::is_floating_point_v<U>) {
        constexpr int digits = std::numeric_limits<U>::digits;
#if defined(__STDCPP_FLOAT16_T__)
        if constexpr (digits == std::numeric_limits<std::float16_t>::digits)
            return initial_byte_size + sizeof(std::float16_t);
        else
#endif
        if constexpr (
#if defined(__STDCPP_BFLOAT16_T__)
            digits == std::numeric_limits<std::bfloat16_t>::digits ||
#endif
            digits == std::numeric_limits<float>::digits)
            return initial_byte_size + sizeof(float);
        else if constexpr (digits == std::numeric_limits<double>::digits)
            return initial_byte_size + sizeof(double);
#if defined(CBOR_HAS_INT128) && defined(__STDCPP_FLOAT128_T__)
        else if constexpr (digits == detail::heads::extended_precision_digits ||
                           digits == std::numeric_limits<std::float128_t>::digits)
            return detail::heads::head_size(std::to_underlying(rfc8746::tag_number::float128_big_endian)) +
                   detail::heads::head_size(sizeof(std::float128_t)) + sizeof(std::float128_t);
#endif
        else
            return detail::no_fixed_size<T>();
    } else if constexpr (requires { detail::reflection::fixed_length<U>::value; }) {
        using E = typename detail::reflection::fixed_length<U>::element;
        constexpr std::size_t n = detail::reflection::fixed_length<U>::value;
        if constexpr (std::same_as<E, char> || std::same_as<E, char8_t> || std::same_as<E, unsigned char> ||
                      std::same_as<E, std::byte>) {
            constexpr auto size = detail::validity::checked_add(detail::heads::head_size(n), n);
            static_assert(size.has_value(), "The fixed size must fit in std::size_t.");
            return *size;
        } else {
            constexpr std::size_t element = fixed_size<E, Root>();
            constexpr auto size =
                detail::validity::checked_mul(n, element).and_then([](std::size_t const elements) {
                    return detail::validity::checked_add(detail::heads::head_size(n), elements);
                });
            static_assert(size.has_value(), "The fixed size must fit in std::size_t.");
            return *size;
        }
    } else if constexpr (detail::is_std_variant<U>) {
        return detail::reflection::dynamic_type_sizes;
    } else if constexpr (has_describe_members<U>) {
        std::size_t size = detail::heads::head_size(*detail::reflection::tag_number_of<U>()) + detail::reflection::straight_reference_size<Root, U>() +
                           detail::reflection::item_head;
        bool fits = true;
        detail::reflection::for_each_field<U>([&](auto i) {
            constexpr std::size_t member = fixed_size<describe::member_t<U, decltype(i)::value>, Root>();
            auto const sum = detail::validity::checked_add(size, member);
            fits = fits && sum.has_value();
            size = sum.value_or(size);
        });
        return fits ? size : detail::no_fixed_size<U>();
    } else if constexpr (detail::reflection::is_inline_optional<U>) {
        constexpr std::size_t value = fixed_size<typename U::value_type, Root>();
        constexpr auto size = detail::validity::checked_add(detail::reflection::inline_optional_head, value);
        static_assert(size.has_value(), "The fixed size must fit in std::size_t.");
        return *size;
    }
    else if constexpr (detail::reflection::is_optional<U>)
        return detail::reflection::dynamic_type_sizes;
    else if constexpr (std::ranges::sized_range<U>)
        return detail::reflection::dynamic_type_sizes;
    else
        return detail::no_fixed_size<T>();
}

template <class T, std::size_t Member, class Root>
consteval std::size_t detail::reflection::member_offset()
{
    using U = std::remove_cv_t<T>;
    std::size_t offset = detail::heads::head_size(*detail::reflection::tag_number_of<U>()) + detail::reflection::straight_reference_size<Root, U>() +
                         detail::reflection::item_head;
    bool before = true;
    detail::reflection::for_each_field<U>([&](auto i) {
        before = before && decltype(i)::value != Member;
        if (before)
            offset += fixed_size<describe::member_t<U, decltype(i)::value>, Root>();
    });
    return Member < describe::members_count<U> ? offset : detail::no_fixed_size<T>();
}

/**
 * @brief Writes a `T` as one Packed CBOR message (`wire`), and reads the message in place or into a `T`.
 *
 * A `char[N]` member stands at a fixed offset, so cbor::schema writes it as a text of all N bytes.
 * cbor::encode() writes the same member as the text before its first NUL.
 *
 * @snippet doc_reference_schema.cpp schema group
 * @see cbor::schema::encode()
 * @see cbor::schema::adopt()
 * @see cbor::schema::%decode()
 *
 * @ingroup schema
 */
template <class T>
class schema
{
    static_assert(detail::reflection::descriptions_valid<T>());

    template <class X>
    static constexpr bool value_holds_no_view = std::is_trivially_copyable_v<X> && !std::same_as<X, std::string_view> &&
                                                !std::same_as<X, std::optional<std::string_view>>;

    friend class cbor::static_dictionary<T>;

public:
    /**
     * @brief Gives the count of bytes that a field of type `U` takes in a message of `T`.
     *
     * With no argument, it gives the size of the root record of `T`.
     * The root record is table entry 16 of the message, behind the description and the fillers, or the first entry
     * behind a description of more than 16 entries.
     * The directory follows the root, and the rump at the end of the message refers to the root.
     * The first entry of the directory is the start of the rump, so the message gives its own end: bytes behind it are
     * the next item of a CBOR sequence and are not read.
     * A number takes its head and its argument of fixed width.
     * A struct takes its class tag, its table reference, a record head of 5 bytes and its fields.
     * A text, a list, a map, an optional of variable size or a `std::variant` takes a reference `6(N)` of 6 bytes.
     * It gives no error at run time.
     * A type that has no fixed size does not compile.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 12 d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 08 d8 80 9a 00 00 00 02 19 00 11 fa 40 20 00 00 5a 00 00 00 04 00 00 00 47 c6 00
     * call: cbor::schema<tire>::fixed_size()
     * result: 18
     * call: cbor::schema<tire>::fixed_size<std::uint16_t>()
     * result: 3
     * call: cbor::schema<tire>::fixed_size<double>()
     * result: 9
     * call: cbor::schema<car>::fixed_size<std::string>()
     * result: 6
     * call: bytes.size()
     * result: 73
     * call: bytes[44]
     * result: '\xd9'
     * @endcode
     *
     * @snippet doc_reference_schema.cpp fixed_size
     * @see cbor::schema::member_offset()
     */
    template <class U = T>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static consteval std::size_t fixed_size()
    {
        return detail::reflection::fixed_size<U, T>();
    }

    /**
     * @brief `description()` gives the table entries that are the same in every message of `T`: the 114 entry of
     * each struct and the description of each element type of a vector of fixed-size structs (`wire`).
     *
     * The bytes are a CBOR sequence (RFC 8742).
     * The compiler makes them.
     * cbor::static_dictionary writes and reads a message without them.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: cbor::schema<car>::description().size()
     * result: 76
     * @endcode
     *
     * @see cbor::static_dictionary
     * @see cbor::schema::encode()
     */
    template <class U = T>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static constexpr std::span<char const> description()
    {
        return detail::reflection::description_of<U>();
    }

    /**
     * @brief Gives the offset of the head of `Member` from the start of the record of `U`.
     *
     * `Member` is a pointer to a described member, `&U::m`.
     * With reflection, `Member` can also be a reflection of the member, `^^U::m`.
     * The record starts with the class tag, the table reference and the record head.
     * The fields follow the key order of RFC 8949 4.2.1: a shorter key first, then the bytes of the key.
     * This order is not the order of declaration.
     * The root record of `T` is table entry 16 of the message; in the example it starts at byte 44.
     * It gives no error at run time.
     * A `Member` of another struct, or a member that the description does not list, does not compile.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 12 d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 08 d8 80 9a 00 00 00 02 19 00 11 fa 40 20 00 00 5a 00 00 00 04 00 00 00 47 c6 00
     * call: cbor::schema<tire>::member_offset<&tire::diameter>()
     * result: 10
     * call: cbor::schema<tire>::member_offset<&tire::pressure>()
     * result: 13
     * call: bytes.size()
     * result: 73
     * call: bytes[54]
     * result: '\x19'
     * call: bytes[57]
     * result: '\xfa'
     * @endcode
     *
     * @snippet doc_reference_schema.cpp member_offset
     * @see cbor::schema::fixed_size()
     */
    template <auto Member, class U = T>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static consteval std::size_t member_offset()
    {
#ifdef __cpp_impl_reflection
        if constexpr (std::is_same_v<decltype(Member), std::meta::info>)
            return detail::reflection::member_offset<U, detail::reflection::member_index_of<std::remove_cv_t<U>, Member>(), T>();
        else
#endif
            return detail::reflection::member_offset<U, detail::reflection::member_index_of<std::remove_cv_t<U>>(Member), T>();
    }

    template <class U, bool Verified>
    class borrowed_accessor;

    /**
     * @brief Reads the part `U` of a message of `T`.
     *
     * A path that starts with `@` starts at `U`.
     * A path that starts with `$` starts at the root.
     * The result is a cbor::result: the value of a number, `bool` or enum; a `std::string_view` of a text; the
     * accessor of a struct, a list or a map.
     * Every result holds the owner of the bytes.
     * The accessor of a `std::variant<A...>` member has `index()` and `get<A>()`.
     * `index()` gives the index of the alternative that the head of its item names.
     * `get<A>()` gives a class alternative as its accessor, a number, `bool` or enum as its value, and a text or
     * byte string as a `std::string_view` into the message.
     * Another alternative gives `incorrect_type`.
     * A path ends at a variant member: `$.pet.name` does not compile.
     * `view` gives a cbor::typed_array_view of a list of numbers.
     * It exists on the root accessor only.
     * `size()` gives the count of a list or a map.
     * An accessor of a vector of fixed-size structs is a random access range of `fixed_element` accessors.
     * `at_path` on a temporary does not compile.
     *
     * A verified read checks, beyond the bounds that every read checks, only the item that it reads:
     * - the head of a fixed field, with its type and its width; a `bool` is `f4` or `f5`;
     * - the reference `6(N)` of a dynamic field, and that its index is populated;
     * - the head and the length of its item: the item ends where its directory entry ends;
     * - the tag of a typed array and the head of a vector of fixed-size structs, each with whole elements, and each
     *   `bool` element 0 or 1;
     * - the class tag that selects the alternative of a variant;
     * - the presence head of an optional struct before its value is read.
     *
     * It does not check the class tag of a struct on its path, the items of an absent optional, the packing prefix,
     * the table count, the length of the directory or the rump. cbor::schema::decode() checks them.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: auto const root = cbor::schema<car>::adopt(std::move(bytes))
     * result: accessor of a car
     * call: auto const tires = root->at_path<"$.tires">()
     * result: accessor of a std::vector<tire> of 2 elements
     * call: tires->size()
     * result: 2
     * call: tires->at_path<"@[1].diameter">()
     * result: 18
     * call: tires->at_path<"$.seats">()
     * result: 5
     * call: auto const t = *tires->begin()
     * result: accessor of a tire in a std::vector<tire>
     * call: t.at_path<"@.diameter">()
     * result: 17
     * call: auto const u = tires->begin()[1]
     * result: accessor of a tire in a std::vector<tire>
     * call: u.at_path<"@.diameter">()
     * result: 18
     * call: auto const track = root->view<"$.track">()
     * result: typed_array_view<double> of 3 elements: 1, 2, 3
     * call: track->size()
     * result: 3
     * call: tires->at_path<"@[]">(0u)
     * result: accessor of a tire in a std::vector<tire>
     * @endcode
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 14 d8 72 81 63 70 65 74 d8 72 82 64 62 61 72 6b 64 6e 61 6d 65 d8 72 82 64 6e 61 6d 65 64 74 6f 79 73 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 0d d8 80 9a 00 00 00 01 c6 1a 00 00 00 01 5a 00 00 00 0c 00 00 00 71 00 00 00 57 00 00 00 69 d9 07 0b d8 81 9a 00 00 00 02 18 03 c6 3a 00 00 00 01 7a 00 00 00 03 72 65 78 c6 00
     * call: auto const house = cbor::schema<home>::adopt(std::move(bytes))
     * result: accessor of a home
     * call: auto const pet = house->at_path<"$.pet">()
     * result: accessor of a std::variant<dog, cat> that holds a dog
     * call: pet->index()
     * result: 0
     * call: auto const rex = pet->get<dog>()
     * result: accessor of a dog
     * call: rex->at_path<"@.name">()
     * result: "rex"
     * call: rex->at_path<"@.bark">()
     * result: 3
     * call: pet->get<cat>()
     * result: unexpected cbor::error::incorrect_type
     * @endcode
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 14 d8 72 82 64 6e 61 6d 65 65 76 61 6c 75 65 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 0e d8 80 9a 00 00 00 02 c6 1a 00 00 00 01 c6 3a 00 00 00 01 5a 00 00 00 0c 00 00 00 5f 00 00 00 4c 00 00 00 56 7a 00 00 00 05 77 69 64 74 68 1b 00 00 00 00 00 00 00 f0 c6 00
     * call: auto const width = cbor::schema<property>::adopt(std::move(bytes))
     * result: accessor of a property
     * call: auto const value = width->at_path<"$.value">()
     * result: accessor of a std::variant<bool, std::int64_t, std::string> that holds a std::int64_t
     * call: value->index()
     * result: 1
     * call: value->get<std::int64_t>()
     * result: 240
     * call: value->get<std::string>()
     * result: unexpected cbor::error::incorrect_type
     * @endcode
     *
     * @retval index_out_of_bounds an index past the end of a list
     * @retval incorrect_type a wrong head of the item that is read; a variant item whose head names no alternative;
     * `get<A>()` of another alternative
     * @retval invalid_tag a tag 28 or a tag 29 where the path reads a head
     * @retval unpopulated_table_index, syntax_error a broken reference
     * @throws std::logic_error a call on a moved-from accessor
     * @snippet doc_reference_schema.cpp accessor
     * @snippet doc_reference_schema.cpp accessor variant
     * @see cbor::schema::adopt()
     * @see cbor::typed_array_view
     *
     * @ingroup schema
     */
    template <class U = T, bool Verified = true>
    class accessor
    {
        static constexpr bool listed = detail::reflection::is_list<U> || detail::reflection::is_map<U>;

        std::shared_ptr<void const> owner;
        std::string_view encoded;
        std::span<char const, detail::reflection::fixed_size<U, T>()> field;
        detail::directory dir;
        CBOR_NO_UNIQUE_ADDRESS std::conditional_t<listed, detail::reflection::reference, std::monostate> items;

        accessor(std::string_view const b, std::span<char const, detail::reflection::fixed_size<U, T>()> const f, detail::directory const d)
            requires(!listed)
            : encoded(b), field(f), dir(d)
        {
        }

        accessor(std::string_view const b, std::span<char const, detail::reflection::fixed_size<U, T>()> const f, detail::directory const d,
                 detail::reflection::reference const r)
            requires(listed)
            : encoded(b), field(f), dir(d), items(r)
        {
        }

        accessor(std::shared_ptr<void const> o, std::string_view const b, std::span<char const, detail::reflection::fixed_size<U, T>()> const f,
                 detail::directory const d)
            requires(!listed)
            : owner(std::move(o)), encoded(b), field(f), dir(d)
        {
        }

        static constexpr bool iterable = detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>;

        static consteval std::size_t stride()
            requires(iterable)
        {
            using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
            if constexpr (detail::reflection::is_fixed_vector<U>)
                return detail::reflection::fixed_width<E>();
            else
                return detail::reflection::fixed_size<E, T>();
        }

        template <fixed_string Path, std::convertible_to<std::size_t>... Index>
            requires(((Path.view().starts_with('@') && detail::reflection::path_valid<U, Path, 1>()) ||
                      (Path.view().starts_with('$') && detail::reflection::path_valid<T, Path, 1>())) &&
                     sizeof...(Index) == detail::reflection::index_arguments<Path>())
        CBOR_ALWAYS_INLINE auto walk(Index const... indexes) const
        {
            std::array<std::size_t, sizeof...(Index)> const i{static_cast<std::size_t>(indexes)...};
            constexpr std::string_view path = Path.view();
            if constexpr (path.starts_with('$')) {
                return detail::reflection::walk_path<T, T, Path, 1, Verified, true>(encoded, root_of(encoded, dir),
                                                                                    dir, 0, i);
            } else if constexpr (detail::reflection::is_typed_array<U> && path.size() > 1) {
                using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
                std::size_t const at = detail::reflection::index_selected<U, Path, 1>(i);
                return detail::reflection::typed_array_element_at<E>(
                    detail::reflection::list_span(encoded, items, sizeof(E)), items.length, at);
            } else if constexpr (detail::reflection::is_fixed_vector<U> && path.size() > 1) {
                using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
                constexpr std::size_t close = detail::reflection::index_end(path, 1);
                using X = typename decltype(detail::reflection::fixed_path_result<T, E, Path, close + 1, Verified>())::type;
                std::size_t const at = detail::reflection::index_selected<U, Path, 1>(i);
                constexpr std::size_t width = detail::reflection::fixed_width<E>();
                auto const position = detail::validity::check_index(at, items.length);
                if (!position) [[unlikely]]
                    return std::expected<X, error>(std::unexpect, position.error());
                return detail::reflection::walk_fixed<T, E, Path, close + 1, Verified>(
                    encoded,
                    detail::validity::element_span(detail::reflection::list_span(encoded, items, width),
                                                   *position, width)
                        .template first<width>(),
                    dir, i);
            } else if constexpr (detail::reflection::is_list<U> && path.size() > 1) {
                using E = std::ranges::range_value_t<U>;
                constexpr std::size_t close = detail::reflection::index_end(path, 1);
                using X = typename decltype(detail::reflection::path_result<T, E, Path, close + 1, Verified>())::type;
                std::size_t const at = detail::reflection::index_selected<U, Path, 1>(i);
                constexpr std::size_t width = detail::reflection::fixed_size<E, T>();
                auto const position = detail::validity::check_index(at, items.length);
                if (!position) [[unlikely]]
                    return std::expected<X, error>(std::unexpect, position.error());
                return detail::reflection::walk_record<T, E, Path, close + 1, Verified>(
                    encoded,
                    detail::validity::element_span(detail::reflection::list_span(encoded, items, width),
                                                   *position, width)
                        .template first<width>(),
                    dir, i);
            } else {
                return detail::reflection::walk_record<T, U, Path, 1, Verified>(encoded, field, dir, i);
            }
        }

        template <class F>
            requires(iterable)
        void for_each(F &f, std::shared_ptr<void const> const *const parent) const
        {
            using E = std::remove_cv_t<std::ranges::range_value_t<U>>;
            using X = std::conditional_t<detail::reflection::is_fixed_vector<U>, fixed_element<E>, E>;
            static_assert(std::is_void_v<std::invoke_result_t<F &, borrowed_accessor<X, Verified> const &>>,
                          "cbor::schema::accessor::for_each: the function must return void");
            auto const list = detail::reflection::list_span(encoded, items, stride());
            for (std::size_t i = 0; i < items.length; ++i) {
                borrowed_accessor<X, Verified> const element(
                    accessor<X, Verified>(encoded,
                                          detail::validity::element_span(
                                              list, *detail::validity::check_index(i, items.length), stride())
                                              .template first<stride()>(),
                                          dir),
                    parent);
                std::invoke(f, element);
            }
        }

        template <fixed_string Path, std::convertible_to<std::size_t>... Index>
        CBOR_ALWAYS_INLINE auto at_path_or_error(Index const... indexes) const
        {
            detail::validity::throw_logic_error_if_empty(owner,
                                                         "cbor::schema::accessor::at_path: the accessor was moved from");
            auto read = walk<Path>(indexes...);
            if constexpr (requires { read->owner; })
                if (read)
                    read->owner = owner;
            if constexpr (requires { (*read)->owner; })
                if (read && *read)
                    (*read)->owner = owner;
            return read;
        }

        friend class schema;

        friend class detail::reflection;

        template <class, bool>
        friend class accessor;

        template <class, bool>
        friend class borrowed_accessor;

    public:
        accessor(accessor const &) = default;

        accessor(accessor &&other) noexcept
            : owner(std::move(other.owner)), encoded(std::exchange(other.encoded, std::string_view())), field(other.field),
              dir(other.dir), items(std::exchange(other.items, {}))
        {
        }

        accessor &operator=(accessor const &) = default;

        accessor &operator=(accessor &&other) noexcept
        {
            owner = std::move(other.owner);
            encoded = std::exchange(other.encoded, std::string_view());
            field = other.field;
            dir = other.dir;
            items = std::exchange(other.items, {});
            return *this;
        }

        ~accessor() = default;

        template <fixed_string Path, class Self, std::convertible_to<std::size_t>... Index>
            requires(((Path.view().starts_with('@') && detail::reflection::path_valid<U, Path, 1>()) ||
                      (Path.view().starts_with('$') && detail::reflection::path_valid<T, Path, 1>())) &&
                     sizeof...(Index) == detail::reflection::index_arguments<Path>() && std::is_lvalue_reference_v<Self>)
        CBOR_ALWAYS_INLINE auto at_path(this Self &&self, Index const... indexes)
        {
            auto read = self.template at_path_or_error<Path>(indexes...);
            return result<typename decltype(read)::value_type>(std::move(read));
        }

        template <fixed_string Path, class Self, std::convertible_to<std::size_t>... Index>
            requires(std::same_as<U, T> && Path.view().starts_with('$') && detail::reflection::path_valid<T, Path, 1>() &&
                     sizeof...(Index) == detail::reflection::index_arguments<Path>())
        auto view(this Self &&self, Index const... indexes)
        {
            using X = typename decltype(detail::reflection::path_result<T, T, Path, 1, Verified>())::type;
            using E = typename decltype([]<class V>(std::type_identity<accessor<V, Verified>>) {
                static_assert(detail::reflection::is_typed_array<V>, "cbor::schema::accessor::view: the path does not end at a typed array");
                return std::type_identity<std::remove_cv_t<std::ranges::range_value_t<V>>>{};
            }(std::type_identity<X>{}))::type;
            auto const list = self.template at_path_or_error<Path>(indexes...);
            if (!list) [[unlikely]]
                return result<typed_array_view<E>>(std::unexpect, list.error());
            return result<typed_array_view<E>>(
                typed_array_view<E>(std::forward_like<Self>(self.owner), detail::reflection::list_span(self.encoded, list->items, sizeof(E))));
        }

        /**
         * @brief Gives the count of the elements of a list, or of the pairs of a map, in the mapped bytes.
         */
        std::size_t size() const
            requires(listed)
        {
            return items.length;
        }

        /**
         * @brief Calls @p f once for each element of the list, in order, and returns nothing.
         *
         * It exists for a vector of records and for a vector of fixed-size structs.
         * @p f takes the element as a `borrowed_accessor const &` and returns `void`.
         * The element is valid during the call of @p f.
         * It cannot be copied or moved out of the call.
         * A value read from it, and a `std::string_view` of a text, lives as long as the owner of this accessor.
         * An exception from @p f passes through.
         * Unlike `std::ranges::for_each`, which returns `std::ranges::in_fun_result`, it returns `void`.
         * No owner is copied for an element.
         *
         * @throws std::logic_error a call on a moved-from accessor
         * @see cbor::schema::borrowed_accessor
         */
        template <class F, class Self>
            requires(std::is_lvalue_reference_v<Self> && iterable)
        void for_each(this Self &&self, F f)
        {
            detail::validity::throw_logic_error_if_empty(
                self.owner, "cbor::schema::accessor::for_each: the accessor was moved from");
            self.for_each(f, &self.owner);
        }

        using iterator = typename decltype(detail::reflection::list_iterator_result<T, U, Verified>())::type;

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        iterator begin(this Self &&self)
        {
            detail::validity::throw_logic_error_if_empty(
                self.owner, "cbor::schema::accessor::begin: the accessor was moved from");
            return iterator(self.owner, self.encoded, detail::reflection::list_span(self.encoded, self.items, stride()), 0, self.items.length,
                            self.dir);
        }

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        iterator end(this Self &&self)
        {
            return iterator(self.owner, self.encoded, detail::reflection::list_span(self.encoded, self.items, stride()), self.items.length,
                            self.items.length, self.dir);
        }

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        iterator cbegin(this Self &&self)
        {
            return self.begin();
        }

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        iterator cend(this Self &&self)
        {
            return self.end();
        }

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        std::reverse_iterator<iterator> rbegin(this Self &&self)
        {
            return std::reverse_iterator<iterator>(self.end());
        }

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        std::reverse_iterator<iterator> rend(this Self &&self)
        {
            return std::reverse_iterator<iterator>(self.begin());
        }

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        std::reverse_iterator<iterator> crbegin(this Self &&self)
        {
            return self.rbegin();
        }

        template <class Self>
            requires(std::is_lvalue_reference_v<Self> && (detail::reflection::is_fixed_vector<U> || detail::reflection::is_record_list<U>))
        std::reverse_iterator<iterator> crend(this Self &&self)
        {
            return self.rend();
        }
    };

    /**
     * @brief Reads one element of type `S` in a vector of fixed-size structs.
     *
     * Such a vector is one byte string of its elements under tag 32873 (`wire`).
     * A path that starts with `@` reads a member of the element at its offset.
     * A path that starts with `$` starts at the root.
     * `*it` of the cbor::schema::accessor of the vector, and `at_path<"@[]">` on it, give this accessor.
     * It holds the owner of the bytes.
     * A path with `$` gives the errors of cbor::schema::accessor.
     * `at_path` on a temporary does not compile.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: auto const root = cbor::schema<car>::adopt(std::move(bytes))
     * result: accessor of a car
     * call: auto const second = root->at_path<"$.tires[]">(1u)
     * result: accessor of a tire in a std::vector<tire>
     * call: second->at_path<"@.diameter">()
     * result: 18
     * call: second->at_path<"@.pressure">()
     * result: 2.25
     * call: second->at_path<"$.seats">()
     * result: 5
     * @endcode
     *
     * @retval index_out_of_bounds an index past the end of the vector, from the step that gave the element
     * @snippet doc_reference_schema.cpp fixed_element
     * @see cbor::schema::accessor
     * @throws std::logic_error a call on a moved-from accessor
     *
     * @ingroup schema
     */
    template <class S, bool Verified>
    class accessor<fixed_element<S>, Verified>
    {
        std::shared_ptr<void const> owner;
        std::string_view encoded;
        std::span<char const, detail::reflection::fixed_width<S>()> element;
        detail::directory dir;

        accessor(std::string_view const b, std::span<char const, detail::reflection::fixed_width<S>()> const e, detail::directory const d)
            : encoded(b), element(e), dir(d)
        {
        }

        template <fixed_string Path, std::convertible_to<std::size_t>... Index>
            requires(((Path.view().starts_with('@') && detail::reflection::path_valid<S, Path, 1>()) ||
                      (Path.view().starts_with('$') && detail::reflection::path_valid<T, Path, 1>())) &&
                     sizeof...(Index) == detail::reflection::index_arguments<Path>())
        CBOR_ALWAYS_INLINE auto walk(Index const... indexes) const
        {
            std::array<std::size_t, sizeof...(Index)> const i{static_cast<std::size_t>(indexes)...};
            if constexpr (Path.view().starts_with('$'))
                return detail::reflection::walk_path<T, T, Path, 1, Verified, true>(encoded, root_of(encoded, dir), dir, 0, i);
            else
                return detail::reflection::walk_fixed<T, S, Path, 1, Verified>(encoded, element, dir, i);
        }

        template <fixed_string Path, std::convertible_to<std::size_t>... Index>
        CBOR_ALWAYS_INLINE auto at_path_or_error(Index const... indexes) const
        {
            detail::validity::throw_logic_error_if_empty(owner,
                                                         "cbor::schema::accessor::at_path: the accessor was moved from");
            auto read = walk<Path>(indexes...);
            if constexpr (requires { read->owner; })
                if (read)
                    read->owner = owner;
            if constexpr (requires { (*read)->owner; })
                if (read && *read)
                    (*read)->owner = owner;
            return read;
        }

        friend class schema;

        friend class detail::reflection;

        template <class, bool>
        friend class accessor;

        template <class, bool>
        friend class borrowed_accessor;

    public:
        template <fixed_string Path, class Self, std::convertible_to<std::size_t>... Index>
            requires(((Path.view().starts_with('@') && detail::reflection::path_valid<S, Path, 1>()) ||
                      (Path.view().starts_with('$') && detail::reflection::path_valid<T, Path, 1>())) &&
                     sizeof...(Index) == detail::reflection::index_arguments<Path>() && std::is_lvalue_reference_v<Self>)
        CBOR_ALWAYS_INLINE auto at_path(this Self &&self, Index const... indexes)
        {
            auto read = self.template at_path_or_error<Path>(indexes...);
            return result<typename decltype(read)::value_type>(std::move(read));
        }
    };

    /**
     * @brief Reads one element of a list during a call of cbor::schema::accessor::for_each().
     *
     * `for_each` gives it as a `const &` to its function, one element after the other.
     * `U` is the record of the element, or `fixed_element<S>` for an element of a vector of fixed-size structs.
     * It holds the bytes, the directory and the bounds of the element, and a pointer to the owner of the accessor that
     * called `for_each`.
     * It is valid during the call of the function and cannot be copied or moved.
     * `at_path` reads as the `at_path` of cbor::schema::accessor and gives the same values and errors.
     * A value and a `std::string_view` copy no owner.
     * A path to a vector of records or of fixed-size structs gives a `borrowed_accessor` of the vector, which copies
     * no owner and offers `for_each` and `size`.
     * A path to another part gives a cbor::schema::accessor, which copies the owner.
     *
     * @see cbor::schema::accessor::for_each()
     *
     * @ingroup schema
     */
    template <class U, bool Verified>
    class borrowed_accessor
    {
        accessor<U, Verified> held;
        std::shared_ptr<void const> const *owner;

        borrowed_accessor(accessor<U, Verified> &&h, std::shared_ptr<void const> const *const o) : held(std::move(h)), owner(o)
        {
        }

        template <class V>
        static consteval bool iterable(std::type_identity<accessor<V, Verified>>)
        {
            return accessor<V, Verified>::iterable;
        }

        static consteval bool iterable(auto)
        {
            return false;
        }

        template <class, bool>
        friend class accessor;

        template <class, bool>
        friend class borrowed_accessor;

    public:
        borrowed_accessor(borrowed_accessor const &) = delete;

        borrowed_accessor &operator=(borrowed_accessor const &) = delete;

        ~borrowed_accessor() = default;

        template <fixed_string Path, std::convertible_to<std::size_t>... Index>
            requires requires(accessor<U, Verified> const &a, Index const... i) { a.template walk<Path>(i...); }
        CBOR_ALWAYS_INLINE auto at_path(Index const... indexes) const
        {
            auto read = held.template walk<Path>(indexes...);
            if constexpr (iterable(std::type_identity<typename decltype(read)::value_type>{})) {
                auto const borrow = [this, &read] {
                    return std::move(read).transform([this]<class V>(accessor<V, Verified> &&list) {
                        return borrowed_accessor<V, Verified>(std::move(list), owner);
                    });
                };
                using X = typename std::invoke_result_t<decltype(borrow) const &>::value_type;
                return result<X>(std::in_place_type<std::expected<X, error>>, borrow);
            } else {
                if constexpr (requires { read->owner; })
                    if (read)
                        read->owner = *owner;
                if constexpr (requires { (*read)->owner; })
                    if (read && *read)
                        (*read)->owner = *owner;
                return result<typename decltype(read)::value_type>(std::move(read));
            }
        }

        /**
         * @brief Gives the count of the elements of the list.
         */
        std::size_t size() const
            requires(accessor<U, Verified>::iterable)
        {
            return held.size();
        }

        /**
         * @brief Calls @p f once for each element of the list, in order, as cbor::schema::accessor::for_each() does.
         */
        template <class F>
            requires(accessor<U, Verified>::iterable)
        void for_each(F f) const
        {
            held.for_each(f, owner);
        }
    };

    template <bool Verified, class... A>
    class accessor<std::variant<A...>, Verified>
    {
        std::shared_ptr<void const> owner;
        std::string_view encoded;
        detail::reflection::variant_reference held;
        detail::directory dir;

        accessor(std::string_view const b, detail::reflection::variant_reference const h, detail::directory const d)
            : encoded(b), held(h), dir(d)
        {
        }

        friend class schema;

        friend class detail::reflection;

        template <class, bool>
        friend class accessor;

    public:
        accessor(accessor const &) = default;

        accessor(accessor &&other) noexcept
            : owner(std::move(other.owner)), encoded(std::exchange(other.encoded, std::string_view())), held(other.held),
              dir(other.dir)
        {
        }

        accessor &operator=(accessor const &) = default;

        accessor &operator=(accessor &&other) noexcept
        {
            owner = std::move(other.owner);
            encoded = std::exchange(other.encoded, std::string_view());
            held = other.held;
            dir = other.dir;
            return *this;
        }

        ~accessor() = default;

        template <class Self>
            requires std::is_lvalue_reference_v<Self>
        std::size_t index(this Self &&self)
        {
            detail::validity::throw_logic_error_if_empty(
                self.owner, "cbor::schema::accessor::index: the accessor was moved from");
            return self.held.index;
        }

        template <class E>
        using alternative_result =
            std::conditional_t<has_describe_members<E>, accessor<E, Verified>,
                               std::conditional_t<detail::reflection::is_string_alternative<E>, std::string_view, E>>;

        template <class E, class Self>
            requires(std::is_lvalue_reference_v<Self> && (std::same_as<E, A> || ...))
        result<alternative_result<E>> get(this Self &&self)
        {
            return result<alternative_result<E>>(self.template get_or_error<E>());
        }

    private:
        template <class E>
        std::expected<alternative_result<E>, error> get_or_error() const
        {
            detail::validity::throw_logic_error_if_empty(owner, "cbor::schema::accessor::get: the accessor was moved from");
            constexpr std::size_t k = detail::reflection::index_in<E>(std::tuple<std::type_identity<A>...>{});
            if (held.index != k) [[unlikely]]
                return std::unexpected(error::incorrect_type);
            if constexpr (detail::reflection::is_string_alternative<E>) {
                return std::string_view(std::span(encoded).subspan(held.data, held.size));
            } else if constexpr (detail::reflection::is_value_alternative<E>) {
                constexpr std::size_t n = detail::reflection::fixed_size<E, E>();
                return detail::reflection::read_fixed_value<E>(std::span<char const>(encoded).subspan(held.data).template first<n>());
            } else {
                constexpr std::size_t n = detail::reflection::fixed_size<E, T>();
                return accessor<E, Verified>(owner, encoded, std::span<char const>(encoded).subspan(held.data).template first<n>(),
                                             dir);
            }
        }
    };

    /**
     * @brief Opens a message and gives the root cbor::schema::accessor.
     *
     * An rvalue moves into a new owner.
     * An owner is read in place.
     * Nothing is copied.
     * An lvalue `std::string` does not compile.
     * `adopt` and `view` check only that the message holds its table, its root and the end that its directory gives.
     * They read no field, and they do not check the packing prefix, the table count, the length of the directory, the
     * tag of the root or the rump: cbor::schema::decode() checks them.
     * Each read of the accessor then checks the one item that it reads.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: cbor::schema<car>::adopt(std::string(bytes)).has_value()
     * result: true
     * call: auto const root = cbor::schema<car>::adopt(std::move(bytes))
     * result: accessor of a car
     * call: root->at_path<"$.make">()
     * result: "Volvo"
     * @endcode
     *
     * @retval too_little_data the message is cut: it is shorter than its table and root, or its end is missing, and its
     * bytes agree with the description of `T` as far as they go
     * @retval incorrect_type a message of another struct whose bytes do not reach the end that they give
     * @throws std::bad_alloc an allocation of the owner fails (the rvalue form)
     * @throws std::logic_error a null or empty owner
     * @snippet doc_reference_schema.cpp path
     * @see cbor::schema::accessor
     * @see cbor::schema::at_path()
     * @see cbor::schema::%decode()
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<accessor<T, true>> adopt(Encoded &&encoded)
    {
        return result<accessor<T, true>>(path_with_owner<true, detail::description_place::inside>(std::make_shared<Encoded const>(std::move(encoded))));
    }

    /**
     * @brief Does not compile: cbor::schema::adopt() moves the bytes into a new owner, so it takes an rvalue.
     */
    template <detail::lvalue_owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<accessor<T, true>> adopt(Encoded &&) =
        CBOR_DELETE("cbor::schema::adopt moves the bytes into a new owner: pass std::move(encoded), or pass a "
                    "std::shared_ptr<T const>");

    /**
     * @brief Opens the message that @p encoded owns, in place.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<accessor<T, true>> view(std::shared_ptr<Encoded const> encoded)
    {
        return result<accessor<T, true>>(path_with_owner<true, detail::description_place::inside>(std::move(encoded)));
    }

    /**
     * @brief Opens the message in bytes that @p owner keeps alive, in place.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<accessor<T, true>> view(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<accessor<T, true>>(path_with_owner<true, detail::description_place::inside>(std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads one value at `Path` and returns a cbor::result of it.
     *
     * It makes the checks of cbor::schema::adopt() and of an accessor in one call and keeps nothing: it checks the
     * item that it reads and no part on the path to it.
     * It exists only for a value that holds no view into the bytes: a number, a `bool`, an enum, or a
     * `std::optional` of one.
     * A path starts with `$`, names a member with `.name` and an element with `[n]`.
     * `[]` takes its index from the next argument.
     * On an array or a vector of `std::uint8_t` or `std::byte`, `[n]` reads one byte.
     * A text, a list or a struct needs a cbor::schema::accessor.
     * A member that `T` does not have, a wrong count of indexes, or a path to a text does not compile.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: cbor::schema<car>::at_path<"$.seats">(bytes)
     * result: 5
     * call: cbor::schema<car>::at_path<"$.tires[1].diameter">(bytes)
     * result: 18
     * call: cbor::schema<car>::at_path<"$.tires[].pressure">(bytes, 0u)
     * result: 2.5
     * call: cbor::schema<car>::at_path<"$.track[2]">(bytes)
     * result: 3
     * call: cbor::schema<car>::at_path<"$.tires[].diameter">(bytes, 1u)
     * result: 18
     * call: cbor::schema<car>::at_path<"$.tires[].pressure">(bytes, 1u)
     * result: 2.25
     * @endcode
     *
     * @retval too_little_data as cbor::schema::adopt()
     * @retval incorrect_type a wrong head of the item that it reads; a message of another struct as cbor::schema::adopt()
     * @retval index_out_of_bounds an index past the end of a list
     * @retval unpopulated_table_index, syntax_error a broken reference
     * @snippet doc_reference_schema.cpp at_path
     * @see cbor::schema::accessor
     * @see cbor::schema::adopt()
     */
    template <fixed_string Path, std::convertible_to<std::size_t>... Index>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && Path.view().starts_with('$') &&
                 detail::reflection::path_valid<T, Path, 1>() && sizeof...(Index) == detail::reflection::index_arguments<Path>() &&
                 value_holds_no_view<typename decltype(detail::reflection::path_result<T, T, Path, 1>())::type>)
    CBOR_ALWAYS_INLINE static auto at_path(std::string_view const encoded, Index const... indexes)
    {
        auto read = at_path_with_directory<Path, true, detail::description_place::inside>(encoded, indexes...);
        return result<typename decltype(read)::value_type>(std::move(read));
    }

    /**
     * @brief Does not compile: a `char const *`, a `char *` and a `char` array give no length of the bytes of CBOR, which can hold a NUL.
     */
    template <fixed_string Path, detail::c_string P, std::convertible_to<std::size_t>... Index>
    static void at_path(P &&, Index const...) =
        CBOR_DELETE("cbor: a char pointer or a char array gives no length of the bytes of CBOR, "
                    "which can hold a NUL; pass std::string_view(arr, N) or a std::span of the bytes");

    /**
     * @brief Reads the whole message into a `T` and returns it in a `cbor::ref<T>` that holds the owner of the bytes.
     *
     * A `std::string_view` member views the bytes.
     * Nothing is copied: an rvalue moves into a new owner, and an owner is read in place.
     * An lvalue `std::string` does not compile.
     * `target` gives the start value, for example `std::pmr` containers with their memory resource; the forms with
     * `target` need a default constructor of `T`.
     * A struct with a default constructor is made with it, and then each described member is set.
     * A class with no default constructor is made by a constructor that takes the described members in the order of
     * the description: decode reads them into a `std::tuple` and calls `std::make_from_tuple`.
     * An element of a container with an allocator makes that tuple with the allocator of the container.
     *
     * It checks every item and the parts that no read of one item checks: the packing prefix, the table count, the
     * length of the directory, the tag of the root and of each struct, the rump and the start of the first item.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: auto const back = cbor::schema<car>::decode(std::move(bytes))
     * result: ref to car{"Volvo", 5, {tire{17, 2.5f}, tire{18, 2.25f}}, {1, 2, 3}}
     * call: (*back)->make
     * result: "Volvo"
     * @endcode
     *
     * @retval too_little_data the message is cut: it is shorter than its table and root, and its bytes agree with the
     * description of `T` as far as they go
     * @retval incorrect_type a message of another struct, shorter or longer, or a wrong head; a variant item whose head names no
     * alternative
     * @retval invalid_tag a tag 28 or a tag 29 in the place of a head
     * @retval syntax_error, unpopulated_table_index a broken directory
     * @retval inadmissible_type_for_tag_content a typed array whose length is not a multiple of its element size
     * @retval nesting_depth_exceeded a variant item, like a list, a map and an optional, is one level deeper than
     * its parent; the value is deeper than the stack of the thread holds, or more than 1024 levels deep
     * @throws std::bad_alloc an allocation of the result fails
     * @throws std::logic_error a null or empty owner
     * @snippet doc_reference_schema.cpp decode
     * @see cbor::schema::encode()
     * @see cbor::schema::adopt()
     * @see cbor::ref
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> decode(Encoded &&encoded)
    {
        return result<ref<T>>(decode_with_owner<true, detail::description_place::inside>(std::move(encoded)));
    }

    /**
     * @brief Does not compile: cbor::schema::decode() moves the bytes into a new owner, so it takes an rvalue.
     */
    template <detail::lvalue_owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> decode(Encoded &&) =
        CBOR_DELETE("cbor::schema::decode moves the bytes into a new owner: pass std::move(encoded), or pass a "
                    "std::shared_ptr<T const>");

    /**
     * @brief Reads the whole message that @p encoded owns into a `T`.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> decode(std::shared_ptr<Encoded const> encoded)
    {
        return result<ref<T>>(decode_with_owner<true, detail::description_place::inside>(std::move(encoded)));
    }

    /**
     * @brief Reads the whole message that @p encoded owns into @p target.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> decode(std::shared_ptr<Encoded const> encoded, T &&target)
    {
        return result<ref<T>>(decode_with_owner<true, detail::description_place::inside>(std::move(encoded), std::move(target)));
    }

    /**
     * @brief Reads the whole message in bytes that @p owner keeps alive into a `T`.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> decode(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<ref<T>>(decode_with_owner<true, detail::description_place::inside>(std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads the whole message in bytes that @p owner keeps alive into @p target.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> decode(std::shared_ptr<void const> owner, Encoded const &encoded, T &&target)
    {
        return result<ref<T>>(decode_with_owner<true, detail::description_place::inside>(std::move(owner), detail::chars_of(encoded),
                                     std::move(target)));
    }

    /**
     * @brief Opens a message as cbor::schema::adopt() does, and does not check the data of the message.
     *
     * It checks every bound, so no read leaves the input.
     * Use it for a message from a peer that you trust.
     * `unverified_adopt` and `unverified_view` give an `accessor<T, false>`.
     * Every accessor that it gives on a path is unverified too, and so is each element of a vector of fixed-size
     * structs.
     * `view` of an unverified accessor does not check the tag of the typed array.
     * A wrong byte of data gives a value, not an error.
     *
     * Not checked:
     * - the tag of each struct;
     * - the head of a number, a `bool`, a fixed string and a `std::array`;
     * - the head byte of a text, a list and a map, and the tag of a typed array;
     * - the prefix of a vector of fixed-size structs;
     * - the start of the table, the fillers before the root and the rump at the end;
     * - the reference `6(N)` of a field: each reference takes the index of its place in its record;
     * - that the length of a typed array is a multiple of its element size;
     * - that a `bool` byte is 0 or 1: any other byte reads as `true`;
     * - in `unverified_decode`, the order of the references and of the items.
     *
     * Checked:
     * - that each head, length and item lies inside the message;
     * - that each directory entry lies between the directory and the rump;
     * - each index against the count of its list, its table or its directory;
     * - the limits of the build and, in `unverified_decode`, the nesting depth.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: cbor::schema<car>::unverified_at_path<"$.seats">(bytes)
     * result: 5
     * call: cbor::schema<car>::unverified_at_path<"$.tires[].diameter">(bytes, 0u)
     * result: 17
     * call: auto const lane = cbor::schema<car>::unverified_adopt(std::string(bytes))
     * result: unverified accessor of a car
     * call: lane->at_path<"$.tires[1].diameter">()
     * result: 18
     * call: auto const copy = cbor::schema<car>::unverified_decode(std::string(bytes))
     * result: ref to car{"Volvo", 5, {tire{17, 2.5f}, tire{18, 2.25f}}, {1, 2, 3}}
     * call: (*copy)->make
     * result: "Volvo"
     * @endcode
     *
     * @retval too_little_data a message that ends too early, or a length past the end
     * @retval index_out_of_bounds an index past the end of a list
     * @retval unpopulated_table_index, syntax_error a reference or a directory entry outside the table or the items
     * @retval incorrect_type a variant item whose head names no alternative. The head chooses the alternative, so
     * these forms compare it too
     * @retval invalid_tag a tag 28 or a tag 29 in the place of the head of a variant item
     * @throws std::bad_alloc an allocation of the owner fails (the rvalue form)
     * @snippet doc_reference_schema.cpp unverified
     * @see cbor::schema::unverified_at_path()
     * @see cbor::schema::unverified_decode()
     * @see cbor::schema::adopt()
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<accessor<T, false>> unverified_adopt(Encoded &&encoded)
    {
        return result<accessor<T, false>>(path_with_owner<false, detail::description_place::inside>(std::make_shared<Encoded const>(std::move(encoded))));
    }

    /**
     * @brief Does not compile: cbor::schema::unverified_adopt() moves the bytes into a new owner, so it takes an
     * rvalue.
     */
    template <detail::lvalue_owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<accessor<T, false>> unverified_adopt(Encoded &&) =
        CBOR_DELETE("cbor::schema::unverified_adopt moves the bytes into a new owner: pass std::move(encoded), or "
                    "pass a std::shared_ptr<T const>");

    /**
     * @brief Opens the message that @p encoded owns, and does not check its data.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<accessor<T, false>> unverified_view(std::shared_ptr<Encoded const> encoded)
    {
        return result<accessor<T, false>>(path_with_owner<false, detail::description_place::inside>(std::move(encoded)));
    }

    /**
     * @brief Opens the message in bytes that @p owner keeps alive, and does not check its data.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<accessor<T, false>> unverified_view(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<accessor<T, false>>(path_with_owner<false, detail::description_place::inside>(std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads one value as cbor::schema::at_path() does, and does not check the data of the message.
     *
     * The checks and the errors of cbor::schema::unverified_adopt() apply.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: cbor::schema<car>::unverified_at_path<"$.seats">(bytes)
     * result: 5
     * call: cbor::schema<car>::unverified_at_path<"$.tires[].diameter">(bytes, 0u)
     * result: 17
     * @endcode
     *
     * @snippet doc_reference_schema.cpp unverified
     * @see cbor::schema::unverified_adopt()
     * @see cbor::schema::at_path()
     */
    template <fixed_string Path, std::convertible_to<std::size_t>... Index>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && Path.view().starts_with('$') &&
                 detail::reflection::path_valid<T, Path, 1>() && sizeof...(Index) == detail::reflection::index_arguments<Path>() &&
                 value_holds_no_view<typename decltype(detail::reflection::path_result<T, T, Path, 1>())::type>)
    CBOR_ALWAYS_INLINE static auto unverified_at_path(std::string_view const encoded, Index const... indexes)
    {
        auto read = at_path_with_directory<Path, false, detail::description_place::inside>(encoded, indexes...);
        return result<typename decltype(read)::value_type>(std::move(read));
    }

    /**
     * @brief Does not compile: a `char const *`, a `char *` and a `char` array give no length of the bytes of CBOR, which can hold a NUL.
     */
    template <fixed_string Path, detail::c_string P, std::convertible_to<std::size_t>... Index>
    static void unverified_at_path(P &&, Index const...) =
        CBOR_DELETE("cbor: a char pointer or a char array gives no length of the bytes of CBOR, "
                    "which can hold a NUL; pass std::string_view(arr, N) or a std::span of the bytes");

    /**
     * @brief Reads the whole message as cbor::schema::decode() does, and does not check the data of the message.
     *
     * The checks and the errors of cbor::schema::unverified_adopt() apply; it also checks the nesting depth.
     * It does not check the order of the references and of the items.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
     * call: auto const copy = cbor::schema<car>::unverified_decode(std::string(bytes))
     * result: ref to car{"Volvo", 5, {tire{17, 2.5f}, tire{18, 2.25f}}, {1, 2, 3}}
     * call: (*copy)->make
     * result: "Volvo"
     * @endcode
     *
     * @snippet doc_reference_schema.cpp unverified
     * @see cbor::schema::unverified_adopt()
     * @see cbor::schema::%decode()
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> unverified_decode(Encoded &&encoded)
    {
        return result<ref<T>>(decode_with_owner<false, detail::description_place::inside>(std::move(encoded)));
    }

    /**
     * @brief Does not compile: cbor::schema::unverified_decode() moves the bytes into a new owner, so it takes an
     * rvalue.
     */
    template <detail::lvalue_owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> unverified_decode(Encoded &&) =
        CBOR_DELETE("cbor::schema::unverified_decode moves the bytes into a new owner: pass std::move(encoded), or "
                    "pass a std::shared_ptr<T const>");

    /**
     * @brief Reads the message that @p encoded owns into a `T`, and does not check its data.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> unverified_decode(std::shared_ptr<Encoded const> encoded)
    {
        return result<ref<T>>(decode_with_owner<false, detail::description_place::inside>(std::move(encoded)));
    }

    /**
     * @brief Reads the message that @p encoded owns into @p target, and does not check its data.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> unverified_decode(std::shared_ptr<Encoded const> encoded, T &&target)
    {
        return result<ref<T>>(decode_with_owner<false, detail::description_place::inside>(std::move(encoded), std::move(target)));
    }

    /**
     * @brief Reads the message in bytes that @p owner keeps alive into a `T`, and does not check its data.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> unverified_decode(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<ref<T>>(decode_with_owner<false, detail::description_place::inside>(std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads the message in bytes that @p owner keeps alive into @p target, and does not check its data.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> unverified_decode(std::shared_ptr<void const> owner, Encoded const &encoded, T &&target)
    {
        return result<ref<T>>(decode_with_owner<false, detail::description_place::inside>(std::move(owner), detail::chars_of(encoded),
                                     std::move(target)));
    }

    /**
     * @brief Writes `value` as one Packed CBOR message (`wire`).
     *
     * The first form returns a new `std::string`.
     * The second form appends to `out` and returns the count of bytes of the message.
     * `out` is a `std::string`, a container of `char`, a `std::span<char>` or a message writer.
     * Only public members are written.
     * Each field has a head of fixed width.
     * So a value does not change the offset of a field.
     * An error of the message writer comes back as its `cbor::error`.
     * A struct with no cbor::tag, two structs with one tag, or a tag of a standard type does not compile.
     *
     * @code{.example}
     * bytes: d8 71 82 9a 00 00 00 12 d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 08 d8 80 9a 00 00 00 02 19 00 11 fa 40 20 00 00 5a 00 00 00 04 00 00 00 47 c6 00
     * call: cbor::schema<tire>::encode(tire{17, 2.5f})
     * result: 73 bytes: d8 71 82 9a 00 00 00 12 d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 08 d8 80 9a 00 00 00 02 19 00 11 fa 40 20 00 00 5a 00 00 00 04 00 00 00 47 c6 00
     * call: std::string out = "x"
     * result: "x"
     * call: auto const n = cbor::schema<tire>::encode(out, tire{17, 2.5f})
     * result: 73
     * call: out.size()
     * result: 74
     * @endcode
     *
     * @retval no_buffer_space a `std::span<char>` is shorter than the message
     * @retval nesting_depth_exceeded the value is deeper than the stack of the thread holds
     * @retval value_too_large the message is longer than 2^32 - 1 bytes
     * @snippet doc_reference_schema.cpp encode
     * @see cbor::schema::%decode()
     * @see cbor::tag
     */
    CBOR_ALWAYS_INLINE static result<std::string> encode(T const &value)
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    {
        return result<std::string>(encode<detail::description_place::inside>(value));
    }

    /**
     * @brief Appends the message of @p value to @p out, and gives the count of bytes of the message.
     */
    template <class Target>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() &&
                 detail::is_target_v<std::remove_reference_t<Target>>)
    CBOR_ALWAYS_INLINE static result<std::size_t> encode(Target &&out, T const &value)
    {
        return result<std::size_t>(encode<detail::description_place::inside>(std::forward<Target>(out), value));
    }

private:
    template <detail::description_place D>
    CBOR_ALWAYS_INLINE static std::expected<std::string, error> encode(T const &value)
    {
        detail::reflection::second_item<T> second;
        second.add(value);
        if (second.too_deep) [[unlikely]]
            return std::unexpected(error::nesting_depth_exceeded);
        auto const size = detail::reflection::encoded_size<T, D>(second);
        if (!size) [[unlikely]]
            return std::unexpected(detail::validity::writer_error(size.error()));
        auto const sum = detail::heads::padded_size(*size);
        if (!sum) [[unlikely]]
            return std::unexpected(sum.error());
        std::size_t const padded = *sum;
        std::string out(padded, '\0');
        auto const written = detail::reflection::write_encoded<false, D>(std::span<char>(out), value, second);
        if (!written) [[unlikely]]
            return std::unexpected(written.error());
        out.resize(*written);
        return out;
    }

    template <detail::description_place D, class Target>
    CBOR_ALWAYS_INLINE static std::expected<std::size_t, error> encode(Target &&target, T const &value)
    {
        using U = std::remove_cvref_t<Target>;
        detail::reflection::second_item<T> second;
        second.add(value);
        if (second.too_deep) [[unlikely]]
            return std::unexpected(error::nesting_depth_exceeded);
        auto const size = detail::reflection::encoded_size<T, D>(second);
        if (!size) [[unlikely]]
            return std::unexpected(detail::validity::writer_error(size.error()));
        auto const sum = detail::heads::padded_size(*size);
        if (!sum) [[unlikely]]
            return std::unexpected(sum.error());
        std::size_t const padded = *sum;
        if constexpr (detail::byte_container<U> && requires { requires std::same_as<std::ranges::range_value_t<U>, char>; }) {
            std::size_t const at = std::ranges::size(target);
            auto const total = detail::validity::checked_add(at, padded);
            if (!total) [[unlikely]]
                return std::unexpected(detail::validity::writer_error(total.error()));
            target.reserve(*total);
            target.insert(target.end(), padded, char{});
            auto const written = detail::reflection::write_encoded<false, D>(std::span<char>(target).subspan(at), value, second);
            target.resize(written ? at + *size : at);
            if (!written) [[unlikely]]
                return std::unexpected(written.error());
            return *size;
        } else if constexpr (!detail::byte_container<U> && requires { std::span<char>(target); }) {
            std::span<char> const out(target);
            if (detail::validity::bytes_fit(*size, out.size())) {
                auto const written = detail::reflection::write_encoded<true, D>(out.first(*size), value, second);
                if (!written) [[unlikely]]
                    return std::unexpected(written.error());
                return *size;
            }
        }
        decltype(auto) message = detail::message_of(target, *size);
        if constexpr (requires { std::span<char>(message); }) {
            std::span<char> const out(message);
            if (!detail::validity::bytes_fit(*size, out.size())) [[unlikely]]
                return std::unexpected(error::no_buffer_space);
            if (auto const written = detail::reflection::write_encoded<true, D>(out.first(*size), value, second); !written) [[unlikely]]
                return std::unexpected(written.error());
            if (auto const r = message.done(*size); !r) [[unlikely]]
                return std::unexpected(detail::validity::writer_error(r.error()));
            return *size;
        } else {
            std::string encoded(padded, '\0');
            auto const written = detail::reflection::write_encoded<false, D>(std::span<char>(encoded), value, second);
            if (!written) [[unlikely]]
                return std::unexpected(written.error());
            encoded.resize(*written);
            if (auto const r = message.append(encoded); !r) [[unlikely]]
                return std::unexpected(detail::validity::writer_error(r.error()));
            if (auto const r = message.done(encoded.size()); !r) [[unlikely]]
                return std::unexpected(detail::validity::writer_error(r.error()));
            return encoded.size();
        }
    }

    static std::span<char const, detail::reflection::fixed_size<T, T>()> root_of(std::string_view const encoded,
                                                                                  detail::directory const dir)
    {
        return std::span<char const>(encoded)
            .subspan(dir.at - sizeof(std::uint32_t) - detail::reflection::item_head - fixed_size())
            .template first<detail::reflection::fixed_size<T, T>()>();
    }

    template <fixed_string Path, bool Verified, detail::description_place D, std::convertible_to<std::size_t>... Index>
    CBOR_ALWAYS_INLINE static auto at_path_with_directory(std::string_view const encoded, Index const... indexes)
    {
        using X = typename decltype(detail::reflection::path_result<T, T, Path, 1, Verified>())::type;
        std::string_view const message = encoded;
        auto const dir = detail::reflection::read_directory<T, D>(message);
        if (!dir) [[unlikely]]
            return std::expected<X, error>(
                std::unexpect, Verified ? detail::reflection::too_little_data_if_truncated<T, D>(message, dir.error()) : dir.error());
        std::array<std::size_t, sizeof...(Index)> const i{static_cast<std::size_t>(indexes)...};
        std::expected<X, error> read = detail::reflection::walk_path<T, T, Path, 1, Verified, true>(
            message,
            std::span<char const>(message)
                .template subspan<detail::reflection::root_at<T, D>(), detail::reflection::fixed_size<T, T>()>(),
            *dir, 0, i);
        if constexpr (Verified)
            if (!read) [[unlikely]]
                return std::expected<X, error>(std::unexpect, detail::reflection::too_little_data_if_truncated<T, D>(message, read.error()));
        return read;
    }

    template <bool Verified, detail::description_place D, owning_range_of_bytes Encoded>
    CBOR_ALWAYS_INLINE static std::expected<accessor<T, Verified>, error> path_with_owner(std::shared_ptr<Encoded const> encoded)
    {
        detail::validity::throw_logic_error_if_null(encoded,
                                                    "cbor::schema::view: the encoded data item is null");
        std::string_view const bytes = detail::chars_of(*encoded);
        return path_with_owner<Verified, D>(std::shared_ptr<void const>(std::move(encoded)), bytes);
    }

    template <bool Verified, detail::description_place D>
    CBOR_ALWAYS_INLINE static std::expected<accessor<T, Verified>, error> path_with_owner(std::shared_ptr<void const> owner, std::string_view const encoded)
    {
        detail::validity::throw_logic_error_if_empty(
            owner, "cbor::schema::view: the owner of the encoded data item is empty");
        std::string_view const message = encoded;
        auto const dir = detail::reflection::read_directory<T, D>(message);
        if (!dir) [[unlikely]]
            return std::unexpected(Verified ? detail::reflection::too_little_data_if_truncated<T, D>(message, dir.error())
                                            : dir.error());
        auto const root = std::span<char const>(message)
                              .template subspan<detail::reflection::root_at<T, D>(), detail::reflection::fixed_size<T, T>()>();
        return accessor<T, Verified>(std::move(owner), message, root, *dir);
    }

    template <bool Verified, detail::description_place D, owning_range_of_bytes Encoded>
    static std::expected<ref<T>, error> decode_with_owner(Encoded &&encoded)
    {
        auto owner = std::make_shared<Encoded const>(std::move(encoded));
        return decode_with_owner<Verified, D>(std::move(owner));
    }

    template <bool Verified, detail::description_place D, owning_range_of_bytes Encoded>
    static std::expected<ref<T>, error> decode_with_owner(std::shared_ptr<Encoded const> encoded)
    {
        detail::validity::throw_logic_error_if_null(encoded,
                                                    "cbor::schema::decode: the encoded data item is null");
        std::string_view const bytes = detail::chars_of(*encoded);
        return decode_with_owner<Verified, D>(std::shared_ptr<void const>(std::move(encoded)), bytes);
    }

    template <bool Verified, detail::description_place D>
    static std::expected<ref<T>, error> decode_with_owner(std::shared_ptr<void const> owner, std::string_view const encoded)
    {
        if constexpr (std::is_default_constructible_v<T>) {
            return decode_with_owner<Verified, D>(std::move(owner), encoded, T{});
        } else {
            detail::validity::throw_logic_error_if_empty(
                owner, "cbor::schema::decode: the owner of the encoded data item is empty");
            std::optional<T> made;
            if (error const refused = read_root<Verified, D>(made, encoded); refused != error{}) [[unlikely]]
                return std::unexpected(refused);
            return ref<T>(std::move(owner), std::move(*made));
        }
    }

    template <bool Verified, detail::description_place D, owning_range_of_bytes Encoded>
    static std::expected<ref<T>, error> decode_with_owner(std::shared_ptr<Encoded const> encoded, T &&target)
    {
        detail::validity::throw_logic_error_if_null(encoded,
                                                    "cbor::schema::decode: the encoded data item is null");
        std::string_view const bytes = detail::chars_of(*encoded);
        return decode_with_owner<Verified, D>(std::shared_ptr<void const>(std::move(encoded)), bytes, std::move(target));
    }

    template <bool Verified, detail::description_place D>
    static std::expected<ref<T>, error> decode_with_owner(std::shared_ptr<void const> owner,
                                                         std::string_view const encoded, T &&target)
    {
        detail::validity::throw_logic_error_if_empty(
            owner, "cbor::schema::decode: the owner of the encoded data item is empty");
        if (error const refused = read_root<Verified, D>(target, encoded); refused != error{}) [[unlikely]]
            return std::unexpected(refused);
        return ref<T>(std::move(owner), std::move(target));
    }

    template <bool Verified, detail::description_place D, class Target>
    static error read_root(Target &out, std::string_view const encoded)
    {
        return detail::read_with_new_budget(encoded, [&out](detail::cursor message, detail::budget &work) {
            error const refused = detail::reflection::read_root<T, Verified, D>(out, message, work);
            if (refused == error{} || !Verified)
                return refused;
            return detail::reflection::too_little_data_if_truncated<T, D>(message, work, refused);
        });
    }
};

/**
 * @brief Writes and reads a message of `T` without its description: the description is a static dictionary
 * (draft-ietf-cbor-packed-19, section 3).
 *
 * Each form has the name, the arguments and the result of the form of cbor::schema.
 * `encode` writes the message without cbor::schema::description(), and the read forms read such a message.
 * Use it to store the description once and the data of each key in another place, for example in two named
 * databases of LMDB.
 * The data form is one well-formed CBOR item: tag 113 on the table without the description and the rump.
 * The count of the table counts only the entries that it holds.
 * The references keep the indices of the message with the description, so only `cbor::static_dictionary<T>` reads
 * the data form.
 * A generic decoder of Packed CBOR does not.
 * The size of the data form plus the size of `description()` is the size of the message.
 * The other errors are the errors of cbor::schema::adopt(), cbor::schema::at_path() and cbor::schema::decode().
 *
 * @code{.example}
 * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
 * call: auto const data = cbor::static_dictionary<car>::encode(car{"Volvo", 5, std::vector<tire>{tire{17, 2.5f}, tire{18, 2.25f}}, std::vector<double>{1.0, 2.0, 3.0}})
 * result: 137 bytes: d8 71 82 9a 00 00 00 12 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 87 00 00 00 48 00 00 00 52 00 00 00 68 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
 * call: data->size()
 * result: 137
 * call: cbor::schema<car>::description().size()
 * result: 76
 * call: bytes.size()
 * result: 213
 * call: cbor::static_dictionary<car>::at_path<"$.seats">(*data)
 * result: 5
 * call: cbor::static_dictionary<car>::decode(std::string(*data))
 * result: ref to car{"Volvo", 5, {tire{17, 2.5f}, tire{18, 2.25f}}, {1, 2, 3}}
 * call: auto const owner = std::make_shared<std::string const>(*data)
 * result: shared_ptr to 137 bytes: d8 71 82 9a 00 00 00 12 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 87 00 00 00 48 00 00 00 52 00 00 00 68 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
 * call: auto const root = cbor::static_dictionary<car>::view(owner)
 * result: accessor of a car
 * call: root->at_path<"$.tires[1].diameter">()
 * result: 18
 * @endcode
 *
 * @retval incorrect_type a message with the description read by cbor::static_dictionary, or the data form read by
 * cbor::schema
 * @snippet doc_reference_schema.cpp description
 * @see cbor::schema::description()
 * @see cbor::schema
 *
 * @ingroup schema
 */
template <class T>
class static_dictionary
{
public:
    /**
     * @brief Opens a message without its description, as cbor::schema::adopt() opens a message.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<typename schema<T>::template accessor<T, true>> adopt(Encoded &&encoded)
    {
        return result<typename schema<T>::template accessor<T, true>>(schema<T>::template path_with_owner<true, detail::description_place::apart>(
            std::make_shared<Encoded const>(std::move(encoded))));
    }

    /**
     * @brief Opens the message without its description that @p encoded owns, as cbor::schema::view() does.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<typename schema<T>::template accessor<T, true>> view(std::shared_ptr<Encoded const> encoded)
    {
        return result<typename schema<T>::template accessor<T, true>>(schema<T>::template path_with_owner<true, detail::description_place::apart>(std::move(encoded)));
    }

    /**
     * @brief Opens the message without its description in bytes that @p owner keeps alive, as cbor::schema::view()
     * does.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<typename schema<T>::template accessor<T, true>> view(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<typename schema<T>::template accessor<T, true>>(schema<T>::template path_with_owner<true, detail::description_place::apart>(
            std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads one value at `Path` of a message without its description, as cbor::schema::at_path() does.
     */
    template <fixed_string Path, std::convertible_to<std::size_t>... Index>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && Path.view().starts_with('$') &&
                 detail::reflection::path_valid<T, Path, 1>() && sizeof...(Index) == detail::reflection::index_arguments<Path>() &&
                 schema<T>::template value_holds_no_view<typename decltype(detail::reflection::path_result<T, T, Path, 1>())::type>)
    CBOR_ALWAYS_INLINE static auto at_path(std::string_view const encoded, Index const... indexes)
    {
        auto read = schema<T>::template at_path_with_directory<Path, true, detail::description_place::apart>(encoded, indexes...);
        return result<typename decltype(read)::value_type>(std::move(read));
    }

    /**
     * @brief Reads the whole message without its description into a `T`, as cbor::schema::decode() does.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> decode(Encoded &&encoded)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<true, detail::description_place::apart>(std::move(encoded)));
    }

    /**
     * @brief Reads the whole message without its description that @p encoded owns into a `T`.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> decode(std::shared_ptr<Encoded const> encoded)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<true, detail::description_place::apart>(std::move(encoded)));
    }

    /**
     * @brief Reads the whole message without its description that @p encoded owns into @p target.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> decode(std::shared_ptr<Encoded const> encoded, T &&target)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<true, detail::description_place::apart>(std::move(encoded), std::move(target)));
    }

    /**
     * @brief Reads the whole message without its description in bytes that @p owner keeps alive into a `T`.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> decode(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<true, detail::description_place::apart>(
            std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads the whole message without its description in bytes that @p owner keeps alive into @p target.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> decode(std::shared_ptr<void const> owner, Encoded const &encoded, T &&target)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<true, detail::description_place::apart>(
            std::move(owner), detail::chars_of(encoded), std::move(target)));
    }

    /**
     * @brief Opens a message without its description, as cbor::schema::unverified_adopt() does.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<typename schema<T>::template accessor<T, false>> unverified_adopt(Encoded &&encoded)
    {
        return result<typename schema<T>::template accessor<T, false>>(schema<T>::template path_with_owner<false, detail::description_place::apart>(
            std::make_shared<Encoded const>(std::move(encoded))));
    }

    /**
     * @brief Opens the message without its description that @p encoded owns, as cbor::schema::unverified_view() does.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<typename schema<T>::template accessor<T, false>> unverified_view(std::shared_ptr<Encoded const> encoded)
    {
        return result<typename schema<T>::template accessor<T, false>>(schema<T>::template path_with_owner<false, detail::description_place::apart>(std::move(encoded)));
    }

    /**
     * @brief Opens the message without its description in bytes that @p owner keeps alive, as
     * cbor::schema::unverified_view() does.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    CBOR_ALWAYS_INLINE static result<typename schema<T>::template accessor<T, false>> unverified_view(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<typename schema<T>::template accessor<T, false>>(schema<T>::template path_with_owner<false, detail::description_place::apart>(
            std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads one value at `Path` of a message without its description, as cbor::schema::unverified_at_path()
     * does.
     */
    template <fixed_string Path, std::convertible_to<std::size_t>... Index>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && Path.view().starts_with('$') &&
                 detail::reflection::path_valid<T, Path, 1>() && sizeof...(Index) == detail::reflection::index_arguments<Path>() &&
                 schema<T>::template value_holds_no_view<typename decltype(detail::reflection::path_result<T, T, Path, 1>())::type>)
    CBOR_ALWAYS_INLINE static auto unverified_at_path(std::string_view const encoded, Index const... indexes)
    {
        auto read = schema<T>::template at_path_with_directory<Path, false, detail::description_place::apart>(encoded, indexes...);
        return result<typename decltype(read)::value_type>(std::move(read));
    }

    /**
     * @brief Reads the whole message without its description into a `T`, as cbor::schema::unverified_decode() does.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> unverified_decode(Encoded &&encoded)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<false, detail::description_place::apart>(std::move(encoded)));
    }

    /**
     * @brief Reads the message without its description that @p encoded owns into a `T`, and does not check its data.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> unverified_decode(std::shared_ptr<Encoded const> encoded)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<false, detail::description_place::apart>(std::move(encoded)));
    }

    /**
     * @brief Reads the message without its description that @p encoded owns into @p target, and does not check its
     * data.
     */
    template <owning_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> unverified_decode(std::shared_ptr<Encoded const> encoded, T &&target)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<false, detail::description_place::apart>(std::move(encoded), std::move(target)));
    }

    /**
     * @brief Reads the message without its description in bytes that @p owner keeps alive into a `T`, and does not
     * check its data.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    static result<ref<T>> unverified_decode(std::shared_ptr<void const> owner, Encoded const &encoded)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<false, detail::description_place::apart>(
            std::move(owner), detail::chars_of(encoded)));
    }

    /**
     * @brief Reads the message without its description in bytes that @p owner keeps alive into @p target, and does
     * not check its data.
     */
    template <borrowed_range_of_bytes Encoded>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() && std::is_default_constructible_v<T>)
    static result<ref<T>> unverified_decode(std::shared_ptr<void const> owner, Encoded const &encoded, T &&target)
    {
        return result<ref<T>>(schema<T>::template decode_with_owner<false, detail::description_place::apart>(
            std::move(owner), detail::chars_of(encoded), std::move(target)));
    }

    /**
     * @brief Writes `value` as one Packed CBOR message without cbor::schema::description(), as cbor::schema::encode()
     * writes a message.
     */
    CBOR_ALWAYS_INLINE static result<std::string> encode(T const &value)
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>())
    {
        return result<std::string>(schema<T>::template encode<detail::description_place::apart>(value));
    }

    /**
     * @brief Appends the message of @p value without its description to @p out, and gives the count of bytes of the
     * message.
     */
    template <class Target>
        requires(has_describe_members<std::remove_cv_t<T>> && tags_registered<T>() &&
                 detail::is_target_v<std::remove_reference_t<Target>>)
    CBOR_ALWAYS_INLINE static result<std::size_t> encode(Target &&out, T const &value)
    {
        return result<std::size_t>(schema<T>::template encode<detail::description_place::apart>(std::forward<Target>(out), value));
    }
};

}
