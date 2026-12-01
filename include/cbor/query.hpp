/**
 * @file
 * Reads values from CBOR with a JSONPath query. Parses a path at
 * compile time or with path::compile at run time. A key or a
 * literal in a path can be in diagnostic notation.
 * https://www.rfc-editor.org/rfc/rfc9535
 * https://datatracker.ietf.org/doc/html/draft-ietf-cbor-edn-literals-28
 */
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <charconv>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "core.hpp"
#include "diagnostic_notation.hpp"
#include "error.hpp"
#include "head.hpp"
#include "item_size.hpp"
#include "lazy.hpp"
#include "path.hpp"
#include "ref.hpp"
#include "rfc3629.hpp"
#include "rfc9535.hpp"
#include "validity.hpp"

namespace cbor
{

struct lazy;

/**
 * @brief Reads the value at a JSONPath (RFC 9535) in `encoded`, with no decode of the rest.
 *
 * The first five forms take the path as a string literal, and the compiler checks it.
 * The other forms take a cbor::path::query that cbor::path::compile() made at run time.
 * A number, `bool`, `std::nullptr_t` or `simple_value` comes back as a value from a `std::string_view`.
 * A text, a byte string or a typed array comes back as a view in a `ref<T>`, and the `ref` holds the owner of the
 * bytes.
 * `T` `std::string` or `std::vector<std::byte>` copies the value out of the bytes.
 * A `lazy` or a cbor::nodelist comes only from a query.
 * No form copies the input bytes.
 * The `Encoded &&` forms move the bytes into a new owner.
 * A path that is not valid or not singular does not compile.
 *
 * @code{.example}
 * message: {"user": {"id": 42, "name": "ann"}}
 * call: cbor::at_path<"$.user.id", std::int64_t>(bytes)
 * result: 42
 * call: auto const owner = std::make_shared<std::string const>(std::move(bytes))
 * result: shared_ptr to 21 bytes: a1 64 75 73 65 72 a2 62 69 64 18 2a 64 6e 61 6d 65 63 61 6e 6e
 * call: auto const name = cbor::at_path<"$.user.name", std::string_view>(owner)
 * result: ref to "ann"
 * call: **name
 * result: "ann"
 * call: auto const q = cbor::path::compile<std::int64_t>("$.user.id")
 * result: cbor::path::query<long long>
 * call: cbor::at_path(*owner, *q)
 * result: 42
 * @endcode
 *
 * @retval key_not_found, index_out_of_bounds, not_indexable a step finds no node
 * @retval incorrect_type, number_out_of_range the node does not read as `T`
 * @retval too_little_data, syntax_error, indefinite_length the bytes up to the node are broken
 * @retval string_length_exceeded, container_elements_exceeded a limit of cbor::limits is set and the item goes past
 * it
 * @throws std::logic_error a null or empty owner, or a moved-from query
 * @snippet doc_reference_path.cpp at_path
 * @see cbor::path::compile()
 * @see cbor::nodelist
 * @see cbor::lazy::at_path()
 *
 * @ingroup path
 */
template <fixed_string Path, class T>
    requires(is_singular_query_v<Path> && scalar_result<T>)
result<T> at_path(std::string_view encoded);

/**
 * @brief Reads a scalar at a path in a range of bytes.
 * @ingroup path
 */
template <fixed_string Path, class T, borrowed_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && scalar_result<T> && !std::is_array_v<std::remove_cvref_t<Encoded>>)
result<T> at_path(Encoded &&encoded)
{
    return at_path<Path, T>(detail::chars_of(encoded));
}

/**
 * @brief Does not compile: a `char const *`, a `char *` and a `char` array give no length of the bytes of CBOR, which can hold a NUL.
 * @ingroup path
 */
template <fixed_string Path, class T, detail::c_string P>
result<T> at_path(P &&) =
    CBOR_DELETE("cbor: a char pointer or a char array gives no length of the bytes of CBOR, "
                "which can hold a NUL; pass std::string_view(arr, N) or a std::span of the bytes");

/**
 * @brief Reads a view at a path in bytes that `owner` keeps alive.
 * @ingroup path
 */
template <fixed_string Path, class T, borrowed_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> at_path(std::shared_ptr<void const> owner, Encoded const &encoded);

/**
 * @brief Reads a view at a path in the bytes of `*owner`.
 * @ingroup path
 */
template <fixed_string Path, class T, owning_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> at_path(std::shared_ptr<Encoded const> owner);

/**
 * @brief Reads a view at a path, and moves the bytes into a new owner.
 * @throws std::bad_alloc an allocation of the owner fails
 * @ingroup path
 */
template <fixed_string Path, class T, owning_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> at_path(Encoded &&encoded);

/**
 * @brief Does not compile: the form of cbor::at_path() that owns the bytes moves them into a new owner, so it takes an
 * rvalue.
 * @ingroup path
 */
template <fixed_string Path, class T, detail::lvalue_owning_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> at_path(Encoded &&) =
    CBOR_DELETE("cbor::at_path moves the bytes into a new owner: pass std::move(encoded), or pass a "
                "std::shared_ptr<T const>");

/**
 * @brief Copies the text or the bytes at a path out of `encoded`.
 * @ingroup path
 */
template <fixed_string Path, copied_value T>
    requires is_singular_query_v<Path>
result<T> at_path(std::basic_string_view<char> encoded);

/**
 * @brief Holds cbor::path::compile(), which parses a JSONPath (RFC 9535) at run time into a cbor::path::query.
 *
 * @snippet doc_reference_path.cpp compile
 * @see cbor::path::compile()
 * @see cbor::path::query
 *
 * @ingroup path
 */
class path
{
    struct selector {
        enum class kind { key, index, wildcard, slice, filter } kind;
        std::size_t key_at;
        std::size_t key_size;
        std::int64_t index;
        std::optional<std::int64_t> start;
        std::optional<std::int64_t> end;
        std::int64_t step;
        std::size_t expression;
    };

    struct segment {
        bool descendant;
        std::size_t selector_at;
        std::size_t selector_count;
    };

    enum class comparison_op { equal, not_equal, less, less_equal, greater, greater_equal };

    struct logical_expr {
        enum class kind {
            logical_or,
            logical_and,
            logical_not,
            comparison,
            filter_query,
            literal,
            length,
            count,
            value
        } kind;
        std::size_t first;
        std::size_t second;
        comparison_op op;
        bool relative;
        bool singular;
    };

    struct parsed_query {
        std::size_t at;
        std::size_t segment_at;
        std::size_t segment_count;
        bool singular;
    };

    struct parsed_expression {
        std::size_t at;
        std::size_t index;
    };

    struct integer {
        std::int64_t value;
        std::size_t at;
    };

    struct query_view {
        std::span<segment const> segments;
        std::span<selector const> selectors;
        std::span<logical_expr const> expressions;
        std::string_view keys;
        std::span<std::expected<std::vector<lazy>, error> const> absolute_nodelists;
    };

    static constexpr bool name_first(char const c)
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || static_cast<unsigned char>(c) > rfc3629::one_octet_last;
    }

    static constexpr bool function_name_char(char const c)
    {
        return (c >= 'a' && c <= 'z') || c == '_' || detail::extended_diagnostic_notation::digit(c);
    }

    static constexpr std::expected<std::optional<integer>, error> read_int(std::string_view const text, std::size_t const at)
    {
        if (at >= text.size())
            return std::nullopt;
        bool const negative = text[at] == '-';
        std::size_t const digits_at = at + (negative ? 1 : 0);
        std::size_t digits_end = digits_at;
        while (digits_end < text.size() && detail::extended_diagnostic_notation::digit(text[digits_end]))
            ++digits_end;
        constexpr std::size_t exact_integer_digits = [] {
            std::array<char, std::numeric_limits<std::int64_t>::digits10 + 1> decimal_text{};
            return static_cast<std::size_t>(std::distance(
                decimal_text.data(),
                std::to_chars(decimal_text.data(), std::to_address(decimal_text.end()), rfc9535::exact_integer_max)
                    .ptr));
        }();
        if (digits_end == digits_at || digits_end - digits_at > exact_integer_digits ||
            (text[digits_at] == '0' && (digits_end > digits_at + 1 || negative)))
            return std::nullopt;
        std::int64_t value = 0;
        for (char const d : std::span(text).subspan(digits_at, digits_end - digits_at))
            value = value * detail::extended_diagnostic_notation::decimal + (d - '0');
        if (value > rfc9535::exact_integer_max) [[unlikely]]
            return std::unexpected(error::invalid_path);
        return integer{negative ? -value : value, digits_end};
    }

    struct syntax_tree {
        std::vector<segment> segments;
        std::vector<selector> selectors;
        std::vector<logical_expr> expressions;
        std::string keys;
        parsed_query top;

        constexpr std::expected<std::size_t, error> parse_string(std::string_view const text, std::size_t const at)
        {
            std::string name;
            auto const next = detail::extended_diagnostic_notation::parse_quoted(text, at, name);
            if (!next) [[unlikely]]
                return next;
            for (char const c : std::span(text).subspan(at + 1, (*next - 1) - (at + 1)))
                if (static_cast<unsigned char>(c) < detail::extended_diagnostic_notation::unescaped_first) [[unlikely]]
                    return std::unexpected(error::invalid_path);
            if (auto const r = detail::extended_diagnostic_notation::append_head(keys, major_type::text_string, name.size(), detail::extended_diagnostic_notation::no_indicator); !r) [[unlikely]]
                return std::unexpected(r.error());
            keys += name;
            return next;
        }

        constexpr std::expected<std::size_t, error> parse_literal(std::string_view const text, std::size_t const at)
        {
            std::string literal;
            auto const next = detail::extended_diagnostic_notation::parse_literal({text, at}, literal);
            if (!next) [[unlikely]]
                return next;
            if (auto const r = detail::extended_diagnostic_notation::append_deterministically_encoded(
                    keys, literal, detail::validity::offset{});
                !r) [[unlikely]]
                return std::unexpected(r.error());
            return next;
        }

        constexpr std::expected<std::pair<std::size_t, selector>, error> parse_selector(std::string_view const text, std::size_t const at)
        {
            selector s{selector::kind::key, keys.size(), 0, 0, std::nullopt, std::nullopt, 1, 0};
            char const c = text[at];
            if (c == '*') {
                s.kind = selector::kind::wildcard;
                return std::pair{at + 1, s};
            }
            if (c == '\'' || c == '"') {
                auto const next = parse_string(text, at);
                if (!next) [[unlikely]]
                    return std::unexpected(next.error());
                s.key_size = keys.size() - s.key_at;
                return std::pair{*next, s};
            }
            if (c == '?') {
                auto const e = parse_logical_or(text, detail::extended_diagnostic_notation::blank_end(text, at + 1));
                if (!e) [[unlikely]]
                    return std::unexpected(e.error());
                s.kind = selector::kind::filter;
                s.expression = e->index;
                return std::pair{e->at, s};
            }
            auto const first = read_int(text, at);
            if (!first) [[unlikely]]
                return std::unexpected(first.error());
            std::size_t next = *first ? detail::extended_diagnostic_notation::blank_end(text, (*first)->at) : at;
            if (next < text.size() && text[next] == ':') {
                s.kind = selector::kind::slice;
                if (*first)
                    s.start = (*first)->value;
                next = detail::extended_diagnostic_notation::blank_end(text, next + 1);
                auto const end = read_int(text, next);
                if (!end) [[unlikely]]
                    return std::unexpected(end.error());
                if (*end) {
                    s.end = (*end)->value;
                    next = detail::extended_diagnostic_notation::blank_end(text, (*end)->at);
                }
                if (next < text.size() && text[next] == ':') {
                    next = detail::extended_diagnostic_notation::blank_end(text, next + 1);
                    auto const step = read_int(text, next);
                    if (!step) [[unlikely]]
                        return std::unexpected(step.error());
                    if (*step) {
                        s.step = (*step)->value;
                        next = (*step)->at;
                    }
                }
                return std::pair{next, s};
            }
            if (*first && next < text.size() && (text[next] == ']' || text[next] == ',')) {
                s.kind = selector::kind::index;
                s.index = (*first)->value;
                return std::pair{(*first)->at, s};
            }
            auto const literal_next = parse_literal(text, at);
            if (!literal_next) [[unlikely]]
                return std::unexpected(literal_next.error());
            s.key_size = keys.size() - s.key_at;
            return std::pair{*literal_next, s};
        }

        constexpr std::expected<std::pair<std::size_t, std::vector<selector>>, error> parse_bracketed(std::string_view const text, std::size_t at)
        {
            std::vector<selector> chosen;
            for (;;) {
                at = detail::extended_diagnostic_notation::blank_end(text, at + 1);
                if (auto const left = detail::validity::check_text_left(text, at, 1); !left) [[unlikely]]
                    return std::unexpected(left.error());
                auto const s = parse_selector(text, at);
                if (!s) [[unlikely]]
                    return std::unexpected(s.error());
                chosen.push_back(s->second);
                at = detail::extended_diagnostic_notation::blank_end(text, s->first);
                if (!detail::validity::check_text_left(text, at, 1) || (text[at] != ',' && text[at] != ']'))
                    [[unlikely]]
                    return std::unexpected(error::invalid_path);
                if (text[at] == ']')
                    return std::pair{at + 1, std::move(chosen)};
            }
        }

        constexpr std::expected<parsed_query, error> parse_segments(std::string_view const text, std::size_t at)
        {
            if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
                return std::unexpected(r.error());
            std::vector<segment> found;
            std::vector<selector> found_selectors;
            bool singular = true;
            for (;;) {
                std::size_t const next = detail::extended_diagnostic_notation::blank_end(text, at);
                if (!detail::validity::check_text_left(text, next, 1) ||
                    (text[next] != '.' && text[next] != '['))
                    break;
                at = next;
                segment s{false, found_selectors.size(), 0};
                std::vector<selector> chosen;
                if (text[at] == '[' || std::string_view{std::span(text).subspan(at)}.starts_with(std::string_view("..["))) {
                    s.descendant = text[at] == '.';
                    auto const b =
                        parse_bracketed(text, at + (s.descendant ? std::string_view("..").size() : 0));
                    if (!b) [[unlikely]]
                        return std::unexpected(b.error());
                    chosen = b->second;
                    at = b->first;
                } else {
                    ++at;
                    if (at < text.size() && text[at] == '.') {
                        s.descendant = true;
                        ++at;
                    }
                    if (at < text.size() && text[at] == '*') {
                        chosen.push_back({selector::kind::wildcard, 0, 0, 0, std::nullopt, std::nullopt, 1, 0});
                        ++at;
                    } else {
                        std::size_t end = at;
                        while (end < text.size() && (name_first(text[end]) || (end != at && detail::extended_diagnostic_notation::digit(text[end]))))
                            ++end;
                        if (end == at) [[unlikely]]
                            return std::unexpected(error::invalid_path);
                        std::size_t const key_at = keys.size();
                        if (auto const r = detail::extended_diagnostic_notation::append_head(keys, major_type::text_string, end - at, detail::extended_diagnostic_notation::no_indicator); !r) [[unlikely]]
                            return std::unexpected(r.error());
                        std::ranges::copy(std::span(text).subspan(at, end - at), std::back_inserter(keys));
                        chosen.push_back({selector::kind::key, key_at, keys.size() - key_at, 0, std::nullopt, std::nullopt, 1, 0});
                        at = end;
                    }
                }
                singular = singular && !s.descendant && chosen.size() == 1 &&
                           (chosen.front().kind == selector::kind::key || chosen.front().kind == selector::kind::index);
                s.selector_count = chosen.size();
                found_selectors.insert(found_selectors.end(), chosen.begin(), chosen.end());
                found.push_back(s);
            }
            for (segment &s : found)
                s.selector_at += selectors.size();
            selectors.insert(selectors.end(), found_selectors.begin(), found_selectors.end());
            parsed_query const p{at, segments.size(), found.size(), singular};
            segments.insert(segments.end(), found.begin(), found.end());
            return p;
        }

        constexpr bool comparable(std::size_t const index) const
        {
            logical_expr const &e = expressions[index];
            return e.kind == logical_expr::kind::literal || e.kind == logical_expr::kind::length ||
                   e.kind == logical_expr::kind::count || e.kind == logical_expr::kind::value ||
                   (e.kind == logical_expr::kind::filter_query && e.singular);
        }

        constexpr std::size_t add_expression(logical_expr const e)
        {
            expressions.push_back(e);
            return expressions.size() - 1;
        }

        constexpr std::expected<parsed_expression, error> parse_function(std::string_view const text, std::size_t const at,
                                                                         std::string_view const name)
        {
            std::vector<std::size_t> arguments;
            std::size_t next = detail::extended_diagnostic_notation::blank_end(text, at + name.size() + 1);
            if (next < text.size() && text[next] == ')')
                ++next;
            else
                for (;;) {
                    auto const a = parse_primary(text, next);
                    if (!a) [[unlikely]]
                        return a;
                    arguments.push_back(a->index);
                    next = detail::extended_diagnostic_notation::blank_end(text, a->at);
                    if (!detail::validity::check_text_left(text, next, 1) ||
                        (text[next] != ',' && text[next] != ')')) [[unlikely]]
                        return std::unexpected(error::invalid_path);
                    if (text[next++] == ')')
                        break;
                    next = detail::extended_diagnostic_notation::blank_end(text, next);
                }
            if (arguments.size() != 1) [[unlikely]]
                return std::unexpected(error::invalid_path);
            std::size_t const argument = arguments.front();
            auto const function = name == "length" ? logical_expr::kind::length
                                          : name == "count" ? logical_expr::kind::count
                                                            : logical_expr::kind::value;
            bool const nodes = expressions[argument].kind == logical_expr::kind::filter_query;
            if (function == logical_expr::kind::length ? !comparable(argument) : !nodes) [[unlikely]]
                return std::unexpected(error::invalid_path);
            return parsed_expression{next, add_expression({function, argument, 0, comparison_op::equal, false, false})};
        }

        constexpr std::expected<parsed_expression, error> parse_primary(std::string_view const text, std::size_t const at)
        {
            if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
                return std::unexpected(r.error());
            if (auto const left = detail::validity::check_text_left(text, at, 1); !left) [[unlikely]]
                return std::unexpected(left.error());
            char const c = text[at];
            if (c == '@' || c == '$') {
                auto const q = parse_segments(text, at + 1);
                if (!q) [[unlikely]]
                    return std::unexpected(q.error());
                return parsed_expression{
                    q->at, add_expression({logical_expr::kind::filter_query, q->segment_at, q->segment_count,
                                           comparison_op::equal, c == '@', q->singular})};
            }
            std::size_t const key_at = keys.size();
            auto const literal = [&](std::size_t const next) {
                return parsed_expression{next, add_expression({logical_expr::kind::literal, key_at, keys.size() - key_at,
                                                               comparison_op::equal, false, false})};
            };
            if (c >= 'a' && c <= 'z') {
                std::size_t end = at;
                while (end < text.size() && function_name_char(text[end]))
                    ++end;
                std::string_view const name{std::span(text).subspan(at, end - at)};
                bool const call = end < text.size() && text[end] == '(';
                if (call && (name == "length" || name == "count" || name == "value"))
                    return parse_function(text, at, name);
                if (call && (name == "match" || name == "search")) [[unlikely]]
                    return std::unexpected(error::invalid_path);
            }
            if (c == '\'' || c == '"') {
                auto const next = parse_string(text, at);
                if (!next) [[unlikely]]
                    return std::unexpected(next.error());
                return literal(*next);
            }
            auto const next = parse_literal(text, at);
            if (!next) [[unlikely]]
                return std::unexpected(next.error());
            return literal(*next);
        }

        static constexpr std::optional<std::pair<comparison_op, std::size_t>> read_comparison_op(std::string_view const text, std::size_t const at)
        {
            constexpr auto ops = std::to_array<std::pair<std::string_view, comparison_op>>(
                {{"==", comparison_op::equal},
                 {"!=", comparison_op::not_equal},
                 {"<=", comparison_op::less_equal},
                 {">=", comparison_op::greater_equal},
                 {"<", comparison_op::less},
                 {">", comparison_op::greater}});
            for (auto const &[token, op] : ops)
                if (std::string_view{std::span(text).subspan(at)}.starts_with(token))
                    return std::pair{op, token.size()};
            return std::nullopt;
        }

        constexpr std::expected<parsed_expression, error> parse_paren(std::string_view const text, std::size_t const at)
        {
            auto const inner = parse_logical_or(text, detail::extended_diagnostic_notation::blank_end(text, at + 1));
            if (!inner) [[unlikely]]
                return inner;
            std::size_t const close = detail::extended_diagnostic_notation::blank_end(text, inner->at);
            if (!detail::validity::check_text_left(text, close, 1) || text[close] != ')') [[unlikely]]
                return std::unexpected(error::invalid_path);
            return parsed_expression{close + 1, inner->index};
        }

        constexpr std::expected<parsed_expression, error> parse_basic(std::string_view const text, std::size_t const at)
        {
            if (auto const left = detail::validity::check_text_left(text, at, 1); !left) [[unlikely]]
                return std::unexpected(left.error());
            if (text[at] == '!') {
                std::size_t const next = detail::extended_diagnostic_notation::blank_end(text, at + 1);
                bool const paren = next < text.size() && text[next] == '(';
                auto const operand = paren ? parse_paren(text, next) : parse_primary(text, next);
                if (!operand) [[unlikely]]
                    return operand;
                if (!paren && expressions[operand->index].kind != logical_expr::kind::filter_query)
                    [[unlikely]]
                    return std::unexpected(error::invalid_path);
                return parsed_expression{operand->at, add_expression({logical_expr::kind::logical_not, operand->index, 0,
                                                                      comparison_op::equal, false, false})};
            }
            if (text[at] == '(')
                return parse_paren(text, at);
            auto const left = parse_primary(text, at);
            if (!left) [[unlikely]]
                return left;
            std::size_t const next = detail::extended_diagnostic_notation::blank_end(text, left->at);
            auto const op = read_comparison_op(text, next);
            if (!op) {
                if (expressions[left->index].kind != logical_expr::kind::filter_query) [[unlikely]]
                    return std::unexpected(error::invalid_path);
                return left;
            }
            auto const right = parse_primary(text, detail::extended_diagnostic_notation::blank_end(text, next + op->second));
            if (!right) [[unlikely]]
                return right;
            if (!comparable(left->index) || !comparable(right->index)) [[unlikely]]
                return std::unexpected(error::invalid_path);
            return parsed_expression{right->at, add_expression({logical_expr::kind::comparison, left->index, right->index,
                                                                op->first, false, false})};
        }

        constexpr std::expected<parsed_expression, error> parse_logical_and(std::string_view const text, std::size_t const at)
        {
            auto const first = parse_basic(text, at);
            if (!first) [[unlikely]]
                return first;
            parsed_expression chain = *first;
            std::optional<std::size_t> last;
            for (;;) {
                std::size_t const next = detail::extended_diagnostic_notation::blank_end(text, chain.at);
                if (!std::string_view{std::span(text).subspan(next)}.starts_with(std::string_view("&&")))
                    return chain;
                auto const right = parse_basic(
                    text, detail::extended_diagnostic_notation::blank_end(text, next + std::string_view("&&").size()));
                if (!right) [[unlikely]]
                    return right;
                std::size_t const left = last ? expressions[*last].second : chain.index;
                std::size_t const node = add_expression({logical_expr::kind::logical_and, left, right->index,
                                                         comparison_op::equal, false, false});
                if (last)
                    expressions[*last].second = node;
                else
                    chain.index = node;
                chain.at = right->at;
                last = node;
            }
        }

        constexpr std::expected<parsed_expression, error> parse_logical_or(std::string_view const text, std::size_t const at)
        {
            if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
                return std::unexpected(r.error());
            auto const first = parse_logical_and(text, at);
            if (!first) [[unlikely]]
                return first;
            parsed_expression chain = *first;
            std::optional<std::size_t> last;
            for (;;) {
                std::size_t const next = detail::extended_diagnostic_notation::blank_end(text, chain.at);
                if (!std::string_view{std::span(text).subspan(next)}.starts_with(std::string_view("||")))
                    return chain;
                auto const right = parse_logical_and(
                    text, detail::extended_diagnostic_notation::blank_end(text, next + std::string_view("||").size()));
                if (!right) [[unlikely]]
                    return right;
                std::size_t const left = last ? expressions[*last].second : chain.index;
                std::size_t const node = add_expression({logical_expr::kind::logical_or, left, right->index,
                                                         comparison_op::equal, false, false});
                if (last)
                    expressions[*last].second = node;
                else
                    chain.index = node;
                chain.at = right->at;
                last = node;
            }
        }
    };

    static constexpr std::expected<syntax_tree, error> parse_query(std::string_view const text)
    {
        syntax_tree q{{}, {}, {}, {}, {}};
        if (text.empty() || text.front() != '$') [[unlikely]]
            return std::unexpected(error::invalid_path);
        auto const top = q.parse_segments(text, 1);
        if (!top) [[unlikely]]
            return std::unexpected(top.error());
        if (top->at != text.size()) [[unlikely]]
            return std::unexpected(error::invalid_path);
        q.top = *top;
        return q;
    }

    static std::expected<lazy, error> find_key(lazy const &node, std::string_view key);

    static std::expected<lazy, error> select_index(lazy const &node, std::int64_t index);

    struct exact_number {
        bool nan;
        bool integral;
        bool negative;
        std::uint64_t magnitude;
        double value;
    };

    static constexpr double two_to_the_64 = 18446744073709551616.0;

    static exact_number number_of(detail::heads::head const &n);

    static detail::taken<detail::heads::head> integer_of(lazy::resolved const &found, detail::budget &work);

    static std::partial_ordering compare_numbers(exact_number const &a, exact_number const &b);

    struct comparables {
        lazy::resolved x;
        lazy::resolved y;
        detail::heads::head h;
        detail::heads::head k;
    };

    static detail::taken<comparables> comparables_of(lazy const &a, lazy const &b, detail::budget &work);

    static constexpr bool is_number(detail::heads::head const &h);

    static std::expected<bool, error> value_equal(lazy const &a, lazy const &b);

    static detail::taken<bool> value_equal(lazy const &a, lazy const &b, detail::budget &work);

    static std::expected<bool, error> value_less(lazy const &a, lazy const &b);

    using comparable = std::variant<std::monostate, lazy, std::uint64_t>;

    static detail::taken<lazy::resolved> resolved_of(lazy const &node, detail::budget &work);

    static std::expected<std::optional<exact_number>, error> number_in(lazy const &node);

    static std::expected<comparable, error> length_of(comparable const &argument);

    static std::expected<comparable, error> comparable_value(query_view const v, std::size_t index,
                                                             lazy const &current, lazy const &root);

    static std::expected<bool, error> test_expression(query_view const v, std::size_t index,
                                                      lazy const &current, lazy const &root);

    struct collected_nodes {
        std::vector<lazy> nodes;

        std::expected<void, error> apply_selector(query_view const v, selector const &s, lazy const &node,
                                                  lazy const &root);

        std::expected<void, error> apply_segment(query_view const v, segment const &s, lazy const &node,
                                                 lazy const &root);
    };

    static std::expected<std::vector<lazy>, error> apply_segments(query_view const v, std::size_t segment_at,
                                                                  std::size_t segment_count,
                                                                  lazy const &start, lazy const &root);

    static std::expected<lazy, error> walk_singular_query(query_view const v, parsed_query const &top,
                                                          lazy const &root);

    static std::expected<std::vector<lazy>, error> walk_query(query_view const v, parsed_query const &top,
                                                              lazy const &root);

    template <fixed_string Path, class Walk>
    static auto apply_compiled(Walk const &walk);

    template <fixed_string Path>
    static constexpr auto const &compiled_of();

    static lazy literal_of(std::string_view keys, logical_expr const &e);

    static constexpr bool selects_nothing(error e);

    static std::expected<bool, error> compared(comparison_op op, comparable const &a, comparable const &b);

    template <class F>
    static std::expected<bool, error> for_each_child(lazy const &node, F const &f);

    template <class F>
    static std::expected<bool, error> for_each_sliced(lazy const &node, selector const &s, F const &f);

    static constexpr std::uint64_t nodes_that_decide_existence = 1;
    static constexpr std::uint64_t nodes_that_decide_value = 2;

    template <fixed_string Path, std::size_t Index>
    static consteval std::uint64_t nodes_that_decide();

    template <fixed_string Path, std::size_t First, std::size_t End>
    static std::expected<lazy, error> generated_singular(lazy const &current);

    template <fixed_string Path, std::size_t Index, std::uint64_t Limit>
    static std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error>
    generated_query(lazy const &start, lazy const &root, std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> absolutes);

    template <fixed_string Path, std::size_t Index>
    static std::expected<comparable, error> generated_operand(lazy const &current, lazy const &root,
                                                              std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> absolutes);

    template <fixed_string Path, std::size_t Index>
    static std::expected<bool, error> generated_test(lazy const &current, lazy const &root,
                                                     std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> absolutes);

    template <fixed_string Path, std::size_t Segment, std::size_t Selector, std::size_t End, std::size_t Count, class F>
    static std::expected<bool, error> generated_selector(lazy const &node, lazy const &root,
                                                         std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> absolutes,
                                                         std::span<std::size_t, Count> counts, F const &f);

    template <fixed_string Path, std::size_t Segment, std::size_t End, std::size_t Count, class F>
    static std::expected<bool, error> generated_segment(lazy const &node, lazy const &root,
                                                        std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> absolutes,
                                                        std::span<std::size_t, Count> counts, F const &f);

    template <fixed_string Path>
    static std::expected<std::vector<lazy>, error> generated_walk(lazy const &root);

    template <class T>
    static std::optional<std::expected<T, error>> try_walk_bytes(query_view const v, parsed_query const &top,
                                                                 std::string_view const encoded)
    {
        return detail::read_with_new_budget(
            encoded, [&](detail::cursor c, detail::budget &work) -> std::optional<std::expected<T, error>> {
                std::string_view view = encoded;
                detail::heads::head h{};
                std::size_t step = 0;
                auto const typed_array_elements = [](std::uint64_t const tag,
                                                     detail::cursor content) -> detail::taken<detail::bytes> {
                    auto [rest, r] = lazy::read_head_within_limits(std::move(content));
                    if (!rest) [[unlikely]]
                        return {std::move(rest), detail::bytes{}};
                    if (error const refused =
                            detail::validity::check_typed_array_content(tag, r.major, r.argument)
                                .error_or(error{});
                        refused != error{}) [[unlikely]]
                        return {detail::cursor::fail(refused), detail::bytes{}};
                    return std::move(rest).take(r.argument);
                };
                for (;;) {
                    for (;;) {
                        auto [rest, t] = lazy::read_head_within_limits(std::move(c));
                        if (!rest) [[unlikely]]
                            return std::unexpected(rest.kind());
                        c = std::move(rest);
                        if (t.major == major_type::tag && detail::heads::is_tag_passed(t.argument))
                            continue;
                        h = t;
                        if (h.major != major_type::tag ||
                            h.argument != std::to_underlying(rfc8949::tag_number::encoded_cbor_data_item))
                            break;
                        auto [after, embedded] = lazy::read_byte_string_of_tag(h.argument, std::move(c));
                        if (!after) [[unlikely]]
                            return std::unexpected(after.kind());
                        view = embedded.text();
                        c = detail::cursor::over(view, work);
                    }
                    if (auto const r =
                            detail::validity::check_pending_items(h.major, h.info, h.argument, c.left());
                        !r) [[unlikely]]
                        return std::unexpected(r.error());
                    if (step == top.segment_count)
                        break;
                    selector const &each = v.selectors[v.segments[top.segment_at + step].selector_at];
                    ++step;
                    if (each.kind == selector::kind::index && h.major == major_type::array) {
                        auto const position = detail::validity::check_index(each.index, h.argument);
                        if (!position) [[unlikely]]
                            return std::unexpected(position.error());
                        for (std::uint64_t skipped = 0; skipped < std::to_underlying(*position); ++skipped) {
                            c = detail::well_formedness::skip_item<false>(std::move(c));
                            if (!c) [[unlikely]]
                                return std::unexpected(c.kind());
                        }
                        continue;
                    }
                    if (each.kind == selector::kind::index && detail::heads::is_typed_array(h)) {
#ifdef __STDCPP_FLOAT128_T__
                        if constexpr (std::is_same_v<T, std::float128_t>)
                            return std::nullopt;
#endif
                        std::size_t const size = detail::validity::typed_array_element_size(h.argument);
                        auto [rest, elements] = typed_array_elements(h.argument, std::move(c));
                        if (!rest) [[unlikely]]
                            return std::unexpected(rest.kind());
                        std::size_t const elements_at = view.size() - rest.left() - elements.size();
                        auto const position =
                            detail::validity::check_index(each.index, elements.size() / size);
                        if (!position) [[unlikely]]
                            return std::unexpected(position.error());
                        auto [after, element] =
                            lazy::read_from(
                                view,
                                elements_at + static_cast<std::size_t>(std::to_underlying(*position)) * size,
                                work)
                                .take(size);
                        if constexpr (std::is_same_v<T, std::span<std::byte const>>)
                            if (step == top.segment_count)
                                return element.span();
                        if (size > sizeof(std::uint64_t)) [[unlikely]]
                            return std::unexpected(error::incorrect_type);
                        if (step != top.segment_count) [[unlikely]]
                            return std::unexpected(error::not_indexable);
                        h = lazy::head_of_typed_array_element(h.argument, element);
                        c = std::move(rest);
                        break;
                    }
                    if (detail::heads::is_typed_array(h)) [[unlikely]]
                        if (auto elements = typed_array_elements(
                                h.argument, lazy::read_from(view, view.size() - c.left(), work));
                            !elements.rest) [[unlikely]]
                            return std::unexpected(elements.rest.kind());
                    if (h.major != major_type::map) [[unlikely]]
                        return std::unexpected(error::not_indexable);
                    detail::bytes named;
                    detail::heads::head key{};
                    if (each.kind == selector::kind::key) {
                        auto [content, n] =
                            detail::read_head(detail::cursor::over(v.keys, work).skip(each.key_at));
                        if (!content) [[unlikely]]
                            return std::unexpected(error::invalid_path);
                        if (static_cast<major_type>(n.major()) != major_type::text_string) [[unlikely]]
                            return std::nullopt;
                        auto [rest, text] = std::move(content).take(n.argument);
                        if (!rest) [[unlikely]]
                            return std::unexpected(error::invalid_path);
                        named = text;
                    } else {
                        key = detail::heads::preferred_head_of_integer(each.index);
                    }
                    bool found = false;
                    for (std::uint64_t i = 0; i < h.argument && !found; ++i) {
                        std::size_t const key_at = view.size() - c.left();
                        auto [content, k] = lazy::read_head_within_limits(lazy::read_from(
                            view, lazy::pass_self_described_cbor_tags(view, key_at, work), work));
                        if (!content) [[unlikely]]
                            return std::unexpected(content.kind());
                        if (each.kind == selector::kind::key) {
                            if (k.major == major_type::text_string) {
                                auto [rest, text] = std::move(content).take(k.argument);
                                if (!rest) [[unlikely]]
                                    return std::unexpected(rest.kind());
                                found = text == named;
                            }
                        } else {
                            auto [rest, same] = lazy::integer_key_equivalent(std::move(content), k, key);
                            if (!rest) [[unlikely]]
                                return std::nullopt;
                            found = same;
                        }
                        c = detail::well_formedness::skip_item<false>(std::move(c));
                        if (!c) [[unlikely]]
                            return std::unexpected(c.kind());
                        if (!found) {
                            c = detail::well_formedness::skip_item<false>(std::move(c));
                            if (!c) [[unlikely]]
                                return std::unexpected(c.kind());
                        }
                    }
                    if (!found) [[unlikely]]
                        return std::unexpected(error::key_not_found);
                }
                if constexpr (std::is_same_v<T, typed_array>) {
                    if (h.major != major_type::tag) [[unlikely]]
                        return std::unexpected(error::incorrect_type);
                    if (error const r = detail::validity::check_typed_array(h.argument, 0).error_or(error{});
                        r != error{}) [[unlikely]]
                        return std::unexpected(r);
                    auto [rest, bytes] = typed_array_elements(h.argument, std::move(c));
                    if (!rest) [[unlikely]]
                        return std::unexpected(rest.kind());
                    return typed_array{h.argument, bytes.span()};
#ifdef __STDCPP_FLOAT128_T__
                } else if constexpr (std::is_same_v<T, std::float128_t>) {
                    return std::nullopt;
#endif
                } else {
                    return lazy::finish(lazy::read_scalar<T>(h, std::move(c)));
                }
            });
    }

    template <class T>
    static std::expected<T, error> walk_query(query_view const v, parsed_query const &top, lazy const &root)
    {
        auto const node = walk_singular_query(v, top, root);
        if (!node) [[unlikely]]
            return std::unexpected(node.error());
        auto const value = node->template get_or_error<T>();
        if (!value) [[unlikely]]
            return std::unexpected(value.error());
        if constexpr (view_result<T>)
            return **value;
        else
            return *value;
    }

    template <class T>
    static std::expected<T, error> walk_bytes(query_view const v, parsed_query const &top, std::string_view const encoded)
    {
        std::string_view const content = detail::dom::decoder::self_described_cbor_content(encoded);
        auto const walked = try_walk_bytes<T>(v, top, content);
        if (walked) [[likely]]
            return *walked;
        return walk_query<T>(v, top,
                             lazy{lazy::top_level_item{std::shared_ptr<void const>{}, content},
                                  0,
                                  {}});
    }

    template <class T>
    static std::expected<T, error> walk_lazy(query_view const v, parsed_query const &top, lazy const &root)
    {
        root.throw_logic_error_if_no_top_level("cbor::lazy::at_path: the lazy holds no top-level item");
        if (root.typed_array_tag != 0) [[unlikely]]
            return walk_query<T>(v, top, root);
        auto const walked = try_walk_bytes<T>(v, top, root.encoded());
        if (walked) [[likely]]
            return *walked;
        return walk_query<T>(v, top, root);
    }

    template <fixed_string Path, class T>
    static std::expected<T, error> walk_query(std::string_view const encoded)
    {
        return apply_compiled<Path>(
            [encoded](query_view const v, parsed_query const &top) { return walk_bytes<T>(v, top, encoded); });
    }

    template <fixed_string Path, class T>
    static std::expected<T, error> walk_query(lazy const &root)
    {
        return apply_compiled<Path>(
            [&root](query_view const v, parsed_query const &top) { return walk_lazy<T>(v, top, root); });
    }

    template <fixed_string Path, class T>
    static std::expected<ref<T>, error> walk_owned_query(lazy const &root)
    {
        auto const r = walk_query<Path, T>(root);
        if (!r) [[unlikely]]
            return std::unexpected(r.error());
        return ref<T>(root.top_level.owner, *r);
    }

    template <fixed_string Path, class T>
    static std::expected<ref<T>, error> walk_query(std::shared_ptr<void const> owner,
                                                          std::string_view const encoded)
    {
        auto const r = walk_query<Path, T>(encoded);
        if (!r) [[unlikely]]
            return std::unexpected(r.error());
        return ref<T>(std::move(owner), *r);
    }

    /// @cond
    template <fixed_string Path, copied_value T>
        requires is_singular_query_v<Path>
    friend result<T> at_path(std::basic_string_view<char> encoded);

    template <fixed_string>
    friend class is_singular_query;

    template <fixed_string Path, class T>
        requires(is_singular_query_v<Path> && scalar_result<T>)
    friend result<T> at_path(std::string_view encoded);

    template <fixed_string Path, class T, borrowed_range_of_bytes Encoded>
        requires(is_singular_query_v<Path> && view_result<T>)
    friend result<ref<T>> at_path(std::shared_ptr<void const> owner, Encoded const &encoded);

    template <fixed_string>
    friend class is_valid_path;

    friend struct lazy;

    friend class detail::canonical_ids;
    /// @endcond

public:
    /**
     * @brief A parsed run-time path with the result type `T`.
     *
     * Only cbor::path::compile() makes one.
     * The query holds its own copy of the path data, and no view into the text of the path.
     * One query reads any number of items.
     * cbor::at_path() and cbor::lazy::at_path() apply it.
     * `result_type` is `ref<T>` for a view type `T`, and `T` otherwise.
     * A moved-from query throws `std::logic_error` when it is applied.
     *
     * @code{.example}
     * message: {"id": 1}
     * call: auto const q = cbor::path::compile<std::int64_t>("$.id")
     * result: cbor::path::query<long long>
     * call: cbor::at_path(bytes, *q)
     * result: 1
     * @endcode
     * @code{.example}
     * message: {"id": 2, "x": 0}
     * call: auto const q = cbor::path::compile<std::int64_t>("$.id")
     * result: cbor::path::query<long long>
     * call: cbor::at_path(bytes, *q)
     * result: 2
     * @endcode
     *
     * @snippet doc_reference_path.cpp query
     * @see cbor::path::compile()
     * @see cbor::at_path()
     *
     * @ingroup path
     */
    template <class T>
        requires path_result<T>
    class query
    {
        std::vector<segment> segments;
        std::vector<selector> selectors;
        std::vector<logical_expr> filters;
        std::string keys;
        parsed_query top{};

        query() = default;

    public:
        using value_type = T;
        using result_type = std::conditional_t<view_result<T>, ref<T>, T>;

        query(query const &) = default;

        query &operator=(query const &) = default;

        query(query &&other) noexcept
            : segments(std::move(other.segments)), selectors(std::move(other.selectors)),
              filters(std::move(other.filters)), keys(std::move(other.keys)),
              top(std::exchange(other.top, parsed_query{}))
        {
        }

        query &operator=(query &&other) noexcept
        {
            segments = std::move(other.segments);
            selectors = std::move(other.selectors);
            filters = std::move(other.filters);
            keys = std::move(other.keys);
            top = std::exchange(other.top, parsed_query{});
            return *this;
        }

        ~query() = default;

        friend class path;
    };

    /**
     * @brief Parses a JSONPath (RFC 9535) at run time and gives a cbor::path::query.
     *
     * The query owns its data, so `%path` can end after the call.
     * `T` is the result type: a scalar, a view type, `cbor::lazy` or cbor::nodelist.
     * The call reads no CBOR.
     * A path at run time reads the same grammar as a path at compile time, with EDN literals in brackets and in
     * filters.
     * `T` outside `path_result` does not compile.
     *
     * @code{.example}
     * message: {"a": [1, 2, 3]}
     * call: auto const owner = std::make_shared<std::string const>(bytes)
     * result: shared_ptr to 7 bytes: a1 61 61 83 01 02 03
     * call: auto const q = cbor::path::compile<cbor::nodelist>("$.a[?@ > 1]")
     * result: cbor::path::query<cbor::nodelist>
     * call: auto const nodes = cbor::at_path(owner, *q)
     * result: nodelist of 2 nodes: 2, 3
     * call: nodes->size()
     * result: 2
     * call: auto const first = cbor::path::compile<cbor::nodelist>("$.a[0]")
     * result: cbor::path::query<cbor::nodelist>
     * call: auto const one = cbor::at_path(owner, *first)
     * result: nodelist of 1 node: 1
     * call: one->size()
     * result: 1
     * call: cbor::path::compile<cbor::lazy>("$.a[1]").has_value()
     * result: true
     * @endcode
     *
     * @retval invalid_path the text is not valid, or it calls `match` or `search`
     * @retval not_singular_query the path selects many nodes and `T` is not `nodelist`
     * @retval nesting_depth_exceeded the path is nested deeper than the stack of the thread holds
     * @snippet doc_reference_path.cpp compile
     * @see cbor::path::query
     * @see cbor::at_path()
     */
    template <class T>
        requires path_result<T>
    static result<query<T>> compile(std::string_view const path)
    {
        auto q = parse_query(path);
        if (!q) [[unlikely]]
            return result<query<T>>(std::unexpect, q.error());
        if (!std::is_same_v<T, nodelist> && !q->top.singular) [[unlikely]]
            return result<query<T>>(std::unexpect, error::not_singular_query);
        query<T> e;
        e.segments = std::move(q->segments);
        e.selectors = std::move(q->selectors);
        e.filters = std::move(q->expressions);
        e.keys = std::move(q->keys);
        e.top = q->top;
        return result<query<T>>(std::move(e));
    }

private:
    template <class T>
    static std::expected<typename query<T>::result_type, error> apply_query_or_error(query<T> const &e,
                                                                                     lazy const &root)
    {
        throw_logic_error_if_query_empty(e);
        query_view const v{e.segments, e.selectors, e.filters, e.keys, {}};
        if constexpr (std::is_same_v<T, nodelist> || std::is_same_v<T, lazy>) {
            if constexpr (std::is_same_v<T, nodelist>)
                return walk_query(v, e.top, root);
            else
                return walk_singular_query(v, e.top, root);
        } else if constexpr (view_result<T>) {
            auto const r = walk_lazy<T>(v, e.top, root);
            if (!r) [[unlikely]]
                return std::unexpected(r.error());
            return ref<T>(root.top_level.owner, *r);
        } else
            return walk_lazy<T>(v, e.top, root);
    }

    template <class T>
    static std::expected<T, error> apply_query_or_error(query<T> const &e, std::string_view const encoded)
    {
        throw_logic_error_if_query_empty(e);
        return walk_bytes<T>({e.segments, e.selectors, e.filters, e.keys, {}}, e.top,
                             encoded);
    }

    template <class T>
    static result<typename query<T>::result_type> apply_query(query<T> const &e, lazy const &root)
    {
        return result<typename query<T>::result_type>(apply_query_or_error(e, root));
    }

    template <scalar_result T>
    static result<T> apply_query(query<T> const &e, std::string_view const encoded)
    {
        return result<T>(apply_query_or_error(e, encoded));
    }

    template <view_result T>
    static result<ref<T>> apply_query(query<T> const &e, std::shared_ptr<void const> owner,
                                      std::string_view const encoded)
    {
        auto const r = apply_query_or_error(e, encoded);
        if (!r) [[unlikely]]
            return result<ref<T>>(std::unexpect, r.error());
        return result<ref<T>>(ref<T>(std::move(owner), *r));
    }

    template <class T>
        requires(std::is_same_v<T, lazy> || std::is_same_v<T, nodelist>)
    static result<T> apply_query(query<T> const &e, std::shared_ptr<void const> owner,
                                 std::string_view const encoded)
    {
        return result<T>(apply_query_or_error(e, lazy::view_top_level_item(std::move(owner), encoded)));
    }

    template <class T>
    static void throw_logic_error_if_query_empty(query<T> const &e)
    {
        detail::validity::throw_logic_error_if(e.top.at == 0,
                                               "cbor::path::query: the query is empty or moved from");
    }

    /// @cond
    template <scalar_result T>
    friend result<T> at_path(std::string_view encoded, query<T> const &e);

    template <view_result T, borrowed_range_of_bytes Encoded>
    friend result<ref<T>> at_path(std::shared_ptr<void const> owner, Encoded const &encoded, query<T> const &e);

    template <class T, borrowed_range_of_bytes Encoded>
        requires(std::is_same_v<T, lazy> || std::is_same_v<T, nodelist>)
    friend result<T> at_path(std::shared_ptr<void const> owner, Encoded const &encoded,
                             typename path::query<T> const &e);
    /// @endcond
};

template <class T>
inline constexpr bool is_path_query_v<path::query<T>> = true;

/**
 * @brief Reads a scalar at a query in `encoded`.
 * @ingroup path
 */
template <scalar_result T>
result<T> at_path(std::string_view const encoded, path::query<T> const &e)
{
    return path::apply_query(e, encoded);
}

/**
 * @brief Reads a scalar at a query in a range of bytes.
 * @ingroup path
 */
template <scalar_result T, borrowed_range_of_bytes Encoded>
    requires(!std::is_array_v<std::remove_cvref_t<Encoded>>)
result<T> at_path(Encoded &&encoded, path::query<T> const &e)
{
    return at_path(detail::chars_of(encoded), e);
}

/**
 * @brief Does not compile: a `char const *`, a `char *` and a `char` array give no length of the bytes of CBOR, which can hold a NUL.
 * @ingroup path
 */
template <scalar_result T, detail::c_string P>
result<T> at_path(P &&, path::query<T> const &) =
    CBOR_DELETE("cbor: a char pointer or a char array gives no length of the bytes of CBOR, "
                "which can hold a NUL; pass std::string_view(arr, N) or a std::span of the bytes");

/**
 * @brief Reads a view at a query in bytes that `owner` keeps alive.
 * @ingroup path
 */
template <view_result T, borrowed_range_of_bytes Encoded>
result<ref<T>> at_path(std::shared_ptr<void const> owner, Encoded const &encoded, path::query<T> const &e)
{
    detail::validity::throw_logic_error_if_empty(
        owner, "cbor::at_path: the owner of the encoded data item is empty");
    return path::apply_query(e, std::move(owner),
                                 detail::chars_of(encoded));
}

/**
 * @brief Gives the lazy or the nodelist at a query in bytes that `owner` keeps alive.
 * @ingroup path
 */
template <class T, borrowed_range_of_bytes Encoded>
    requires(std::is_same_v<T, lazy> || std::is_same_v<T, nodelist>)
result<T> at_path(std::shared_ptr<void const> owner, Encoded const &encoded, typename path::query<T> const &e)
{
    return path::apply_query(e, std::move(owner), detail::chars_of(encoded));
}

/**
 * @brief Reads the result of a query in the bytes of `*owner`.
 * @ingroup path
 */
template <class T, owning_range_of_bytes Encoded>
    requires(view_result<T> || std::is_same_v<T, lazy> || std::is_same_v<T, nodelist>)
result<typename path::query<T>::result_type> at_path(std::shared_ptr<Encoded const> owner,
                                                    path::query<T> const &e)
{
    detail::validity::throw_logic_error_if_null(owner, "cbor::at_path: the encoded data item is null");
    std::string_view const bytes = detail::chars_of(*owner);
    return at_path(std::move(owner), bytes, e);
}

/**
 * @brief Reads the result of a query, and moves the bytes into a new owner.
 * @throws std::bad_alloc an allocation of the owner fails
 * @ingroup path
 */
template <class T, owning_range_of_bytes Encoded>
    requires(view_result<T> || std::is_same_v<T, lazy> || std::is_same_v<T, nodelist>)
result<typename path::query<T>::result_type> at_path(Encoded &&encoded, path::query<T> const &e)
{
    return at_path(std::make_shared<Encoded const>(std::move(encoded)), e);
}

/**
 * @brief Does not compile: the form of cbor::at_path() that owns the bytes moves them into a new owner, so it takes an
 * rvalue.
 * @ingroup path
 */
template <class T, detail::lvalue_owning_range_of_bytes Encoded>
    requires(view_result<T> || std::is_same_v<T, lazy> || std::is_same_v<T, nodelist>)
result<typename path::query<T>::result_type> at_path(Encoded &&, path::query<T> const &) =
    CBOR_DELETE("cbor::at_path moves the bytes into a new owner: pass std::move(encoded), or pass a "
                "std::shared_ptr<T const>");

template <fixed_string Path>
class is_valid_path
    : public std::bool_constant<path::parse_query(Path.view()).has_value()>
{
};

inline std::expected<lazy, error> path::select_index(lazy const &node, std::int64_t const index)
{
    node.throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    return detail::read_with_new_budget(
        node.top_level.encoded,
        [&node, index](detail::cursor, detail::budget &work) -> std::expected<lazy, error> {
            auto const [rest, found] = lazy::resolve(node, work);
            if (!rest) [[unlikely]]
                return std::unexpected(rest.kind());
            if (found.h.major != major_type::array && !detail::heads::is_typed_array(found.h))
                return lazy::finish(
                    lazy::find_key(found, detail::heads::preferred_head_of_integer(index), work));
            return lazy::finish(lazy::select_index(found, index, work));
        });
}

template <std::size_t N>
result<lazy> lazy::at(edn_literal<N> const &key) const
{
    return result<lazy>(at_or_error(key));
}

template <std::size_t N>
std::expected<lazy, error> lazy::at_or_error(edn_literal<N> const &key) const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    std::string_view const encoded(std::span(key.encoded));
    auto const selected = detail::read_with_new_budget(
        top_level.encoded,
        [this, encoded](detail::cursor, detail::budget &work) -> std::optional<std::expected<lazy, error>> {
            auto const [rest, h] = detail::read_head(detail::cursor::over(encoded, work));
            auto const major = static_cast<major_type>(h.major());
            if (!rest || (major != major_type::unsigned_integer && major != major_type::negative_integer))
                return std::nullopt;
            return finish(select_integer_key_or_index(
                *this, detail::heads::head{major, static_cast<std::uint8_t>(h.info()), h.argument}, true,
                work));
        });
    if (selected)
        return *selected;
    return path::find_key(*this, encoded);
}

inline std::expected<lazy, error> path::find_key(lazy const &node, std::string_view const key)
{
    node.throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    return detail::read_with_new_budget(
        node.top_level.encoded,
        [&node, key](detail::cursor, detail::budget &work) -> std::expected<lazy, error> {
            auto [text, literal] = detail::read_head(detail::cursor::over(key, work));
            auto const [rest, found] = lazy::resolve(node, work);
            if (!rest) [[unlikely]]
                return std::unexpected(rest.kind());
            if (text && static_cast<major_type>(literal.major()) == major_type::text_string) {
                std::size_t const size = text.left();
                return lazy::finish(lazy::find_key(found, std::move(text).take(size).value.text(), work));
            }
            if (found.h.major != major_type::map) [[unlikely]]
                return std::unexpected(error::not_indexable);
            std::size_t at = found.content_at;
            for (std::uint64_t i = 0; i < found.h.argument; ++i) {
                detail::cursor after_key = detail::well_formedness::skip_item<false>(
                    lazy::read_from(found.source.encoded, at, work));
                if (!after_key) [[unlikely]]
                    return std::unexpected(after_key.kind());
                auto const [compared, match] =
                    detail::canonical_ids::keys_equivalent(found.source, at, key, 0, work);
                if (!compared) [[unlikely]]
                    return std::unexpected(compared.kind());
                if (match)
                    return lazy{found.source, found.source.encoded.size() - after_key.left(), {}};
                detail::cursor const after_value =
                    detail::well_formedness::skip_item<false>(std::move(after_key));
                if (!after_value) [[unlikely]]
                    return std::unexpected(after_value.kind());
                at = found.source.encoded.size() - after_value.left();
            }
            return std::unexpected(error::key_not_found);
        });
}

inline path::exact_number path::number_of(detail::heads::head const &n)
{
    if (n.major == major_type::unsigned_integer)
        return {false, true, false, n.argument, 0.0};
    if (n.major == major_type::negative_integer)
        return {false, true, true, n.argument, 0.0};
    double const d = detail::ieee754::decode_float(n.info, n.argument);
    if (std::isnan(d))
        return {true, false, false, 0, d};
    if (std::trunc(d) != d || d >= two_to_the_64 || d < -two_to_the_64)
        return {false, false, d < 0.0, 0, d};
    if (d >= 0.0)
        return {false, true, false, static_cast<std::uint64_t>(d), 0.0};
    if (d == -two_to_the_64)
        return {false, true, true, std::numeric_limits<std::uint64_t>::max(), 0.0};
    return {false, true, true, static_cast<std::uint64_t>(-d) - 1u, 0.0};
}

inline detail::taken<detail::heads::head> path::integer_of(lazy::resolved const &found, detail::budget &work)
{
    detail::cursor content = lazy::read_from(found.source.encoded, found.content_at, work);
    if (!detail::heads::is_bignum(found.h.major, found.h.argument))
        return {std::move(content), found.h};
    auto [rest, c] =
        lazy::read_head_within_limits(lazy::read_from(found.source.encoded, found.content_at, work));
    if (!rest || c.major != major_type::byte_string)
        return {std::move(content), found.h};
    auto [after, magnitude] = std::move(rest).take(c.argument);
    if (!after) [[unlikely]]
        return {std::move(after), detail::heads::head{}};
    auto const n = lazy::convert_bignum_to_integer(found.h.argument, magnitude);
    if (!n)
        return {std::move(content), found.h};
    return {std::move(after), *n};
}

inline std::partial_ordering path::compare_numbers(exact_number const &a, exact_number const &b)
{
    if (a.nan || b.nan)
        return std::partial_ordering::unordered;
    auto const integers = [](exact_number const &x, exact_number const &y) {
        if (x.negative != y.negative)
            return x.negative ? std::partial_ordering::less : std::partial_ordering::greater;
        auto const order = x.magnitude <=> y.magnitude;
        return x.negative ? 0 <=> order : std::partial_ordering(order);
    };
    if (a.integral && b.integral)
        return integers(a, b);
    if (!a.integral && !b.integral)
        return a.value <=> b.value;
    exact_number const &i = a.integral ? a : b;
    exact_number const &f = a.integral ? b : a;
    std::partial_ordering order = std::partial_ordering::equivalent;
    if (f.value >= two_to_the_64)
        order = std::partial_ordering::less;
    else if (f.value < -two_to_the_64)
        order = std::partial_ordering::greater;
    else {
        detail::heads::head const whole =
            std::trunc(f.value) >= 0.0
                ? detail::heads::head{major_type::unsigned_integer, 0, static_cast<std::uint64_t>(std::trunc(f.value))}
                : detail::heads::head{major_type::negative_integer, 0, static_cast<std::uint64_t>(-std::trunc(f.value)) - 1u};
        order = integers(i, number_of(whole));
        if (order == 0)
            order = f.value > std::trunc(f.value) ? std::partial_ordering::less : std::partial_ordering::greater;
    }
    return a.integral ? order : 0 <=> order;
}

inline detail::taken<std::pair<std::uint64_t, std::size_t>>
detail::canonical_ids::intern_value(lazy::top_level_item const &source, std::size_t const at, budget &work)
{
    using interned = std::pair<std::uint64_t, std::size_t>;
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return {cursor::fail(r.error()), interned{}};
    auto [resolved_rest, resolved] = lazy::resolve_container(source, at, work);
    if (!resolved_rest) [[unlikely]]
        return {std::move(resolved_rest), interned{}};
    lazy::top_level_item const &inner = resolved.source;
    auto [content, h] = path::integer_of(resolved, work);
    if (!content) [[unlikely]]
        return {std::move(content), interned{}};
    auto const done = [&](std::uint64_t const id, cursor end_of_inner) -> taken<interned> {
        if (inner.encoded.data() == source.encoded.data()) {
            std::size_t const end = inner.encoded.size() - end_of_inner.left();
            return {std::move(end_of_inner), interned{id, end}};
        }
        cursor outer = well_formedness::skip_item<false>(lazy::read_from(source.encoded, at, work));
        std::size_t const end = source.encoded.size() - outer.left();
        return {std::move(outer), interned{id, end}};
    };
    bool const integral = h.major == major_type::unsigned_integer || h.major == major_type::negative_integer;
    bool const floating = detail::heads::is_floating_point(h.major, h.info);
    if (integral || floating) {
        path::exact_number const n = path::number_of(h);
        if (n.nan) {
            mark_unequal();
            return done(id_of(kind::nan, 0, {}), std::move(content));
        }
        if (n.integral)
            return done(id_of(n.negative ? kind::negative_integer : kind::positive_integer, n.magnitude, {}),
                        std::move(content));
        return done(id_of(kind::floating, std::bit_cast<std::uint64_t>(n.value), {}), std::move(content));
    }
    switch (h.major) {
    case major_type::byte_string:
    case major_type::text_string: {
        auto [rest, s] = std::move(content).take(h.argument);
        if (!rest) [[unlikely]]
            return {std::move(rest), interned{}};
        return done(id_of({h.major == major_type::byte_string ? kind::byte_string : kind::text_string, 0, s,
                           children_end(), 0}),
                    std::move(rest));
    }
    case major_type::array:
    case major_type::map: {
        bool const map = h.major == major_type::map;
        if (auto const r = detail::validity::check_pending_items(h.major, h.info, h.argument, content.left());
            !r) [[unlikely]]
            return {cursor::fail(r.error()), interned{}};
        std::size_t next = inner.encoded.size() - content.left();
        std::vector<std::uint64_t> items;
        std::vector<std::pair<std::uint64_t, std::uint64_t>> key_value_pairs;
        for (std::uint64_t i = 0; i < h.argument; ++i) {
            auto const [key_rest, key] = intern_value(inner, next, work);
            if (!key_rest) [[unlikely]]
                return {cursor::fail(key_rest.kind()), interned{}};
            next = key.second;
            if (!map) {
                items.push_back(key.first);
                continue;
            }
            auto const [value_rest, value] = intern_value(inner, next, work);
            if (!value_rest) [[unlikely]]
                return {cursor::fail(value_rest.kind()), interned{}};
            next = value.second;
            key_value_pairs.emplace_back(key.first, value.first);
        }
        if (map)
            return done(id_of(std::move(key_value_pairs)), lazy::read_from(inner.encoded, next, work));
        return done(id_of(kind::array, 0, items), lazy::read_from(inner.encoded, next, work));
    }
    case major_type::tag: {
        auto const [rest, tagged] = intern_value(inner, inner.encoded.size() - content.left(), work);
        if (!rest) [[unlikely]]
            return {cursor::fail(rest.kind()), interned{}};
        std::array<std::uint64_t, 1> const item{tagged.first};
        return done(id_of(kind::tag, h.argument, item), lazy::read_from(inner.encoded, tagged.second, work));
    }
    default: {
        std::array<std::uint64_t, 1> const info{h.info};
        return done(id_of(kind::simple, h.argument, info), std::move(content));
    }
    }
}

inline detail::taken<path::comparables> path::comparables_of(lazy const &a, lazy const &b,
                                                             detail::budget &work)
{
    auto [x_rest, x] = resolved_of(a, work);
    if (!x_rest) [[unlikely]]
        return {std::move(x_rest), comparables{}};
    auto [y_rest, y] = resolved_of(b, work);
    if (!y_rest) [[unlikely]]
        return {std::move(y_rest), comparables{}};
    auto [h_rest, h] = integer_of(x, work);
    if (!h_rest) [[unlikely]]
        return {std::move(h_rest), comparables{}};
    auto [k_rest, k] = integer_of(y, work);
    if (!k_rest) [[unlikely]]
        return {std::move(k_rest), comparables{}};
    return {std::move(k_rest), comparables{std::move(x), std::move(y), h, k}};
}

constexpr bool path::is_number(detail::heads::head const &h)
{
    return h.major == major_type::unsigned_integer || h.major == major_type::negative_integer ||
           detail::heads::is_floating_point(h.major, h.info);
}

inline std::expected<bool, error> path::value_equal(lazy const &a, lazy const &b)
{
    return detail::read_with_new_budget(a.top_level.encoded, [&a, &b](detail::cursor, detail::budget &work) {
        return lazy::finish(value_equal(a, b, work));
    });
}

inline detail::taken<bool> path::value_equal(lazy const &a, lazy const &b, detail::budget &work)
{
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return {detail::cursor::fail(r.error()), false};
    auto [compared, comparison] = comparables_of(a, b, work);
    if (!compared) [[unlikely]]
        return {std::move(compared), false};
    auto const &[x, y, h, k] = comparison;
    if (is_number(h) && is_number(k))
        return {std::move(compared), compare_numbers(number_of(h), number_of(k)) == 0};
    if (h.major != k.major || detail::heads::is_floating_point(h.major, h.info) ||
        detail::heads::is_floating_point(k.major, k.info))
        return {std::move(compared), false};
    switch (h.major) {
    case major_type::byte_string:
    case major_type::text_string: {
        auto [s_rest, s] = lazy::read_from(x.source.encoded, x.content_at, work).take(h.argument);
        if (!s_rest) [[unlikely]]
            return {std::move(s_rest), false};
        auto [t_rest, t] = lazy::read_from(y.source.encoded, y.content_at, work).take(k.argument);
        if (!t_rest) [[unlikely]]
            return {std::move(t_rest), false};
        return {std::move(t_rest), s == t};
    }
    case major_type::array: {
        if (h.argument != k.argument)
            return {std::move(compared), false};
        auto const items_exceed_bytes = [](lazy::resolved const &found) {
            return detail::validity::check_pending_items(found.h.major, found.h.info, found.h.argument,
                                                         found.source.encoded.size() - found.content_at)
                .error_or(error{});
        };
        if (error const r = items_exceed_bytes(x); r != error{}) [[unlikely]]
            return {detail::cursor::fail(r), false};
        if (error const r = items_exceed_bytes(y); r != error{}) [[unlikely]]
            return {detail::cursor::fail(r), false};
        std::size_t x_at = x.content_at;
        std::size_t y_at = y.content_at;
        for (std::uint64_t left = h.argument; left != 0;) {
            auto same = value_equal(lazy{x.source, x_at, {}}, lazy{y.source, y_at, {}}, work);
            if (!same.rest || !same.value)
                return same;
            --left;
            if (left == 0)
                break;
            detail::cursor const after_x =
                detail::well_formedness::skip_item<false>(lazy::read_from(x.source.encoded, x_at, work));
            detail::cursor const after_y =
                detail::well_formedness::skip_item<false>(lazy::read_from(y.source.encoded, y_at, work));
            if (!after_x) [[unlikely]]
                return {detail::cursor::fail(after_x.kind()), false};
            if (left > after_x.left()) [[unlikely]]
                return {detail::cursor::fail(error::too_little_data), false};
            if (!after_y) [[unlikely]]
                return {detail::cursor::fail(after_y.kind()), false};
            if (left > after_y.left()) [[unlikely]]
                return {detail::cursor::fail(error::too_little_data), false};
            x_at = x.source.encoded.size() - after_x.left();
            y_at = y.source.encoded.size() - after_y.left();
        }
        return {std::move(compared), true};
    }
    case major_type::map: {
        if (h.argument != k.argument)
            return {std::move(compared), false};
        detail::canonical_ids ids;
        auto const [p_rest, p] = ids.intern_value(a.top_level, a.offset, work);
        if (!p_rest) [[unlikely]]
            return {detail::cursor::fail(p_rest.kind()), false};
        auto const [q_rest, q] = ids.intern_value(b.top_level, b.offset, work);
        if (!q_rest) [[unlikely]]
            return {detail::cursor::fail(q_rest.kind()), false};
        return {std::move(compared), !ids.unequal() && p.first == q.first};
    }
    case major_type::tag:
        if (h.argument != k.argument)
            return {std::move(compared), false};
        return value_equal(lazy{x.source, x.content_at, {}}, lazy{y.source, y.content_at, {}}, work);
    default:
        return {std::move(compared), h.info == k.info && h.argument == k.argument};
    }
}

inline std::expected<bool, error> path::value_less(lazy const &a, lazy const &b)
{
    return detail::read_with_new_budget(
        a.top_level.encoded, [&a, &b](detail::cursor, detail::budget &work) -> std::expected<bool, error> {
            auto const [compared, comparison] = comparables_of(a, b, work);
            if (!compared) [[unlikely]]
                return std::unexpected(compared.kind());
            auto const &[x, y, h, k] = comparison;
            if (is_number(h) && is_number(k))
                return compare_numbers(number_of(h), number_of(k)) < 0;
            if (h.major != major_type::text_string || k.major != major_type::text_string)
                return false;
            auto const [s_rest, s] = lazy::read_from(x.source.encoded, x.content_at, work).take(h.argument);
            if (!s_rest) [[unlikely]]
                return std::unexpected(s_rest.kind());
            auto const [t_rest, t] = lazy::read_from(y.source.encoded, y.content_at, work).take(k.argument);
            if (!t_rest) [[unlikely]]
                return std::unexpected(t_rest.kind());
            return s < t;
        });
}

inline std::expected<path::comparable, error> path::length_of(comparable const &argument)
{
    if (!std::holds_alternative<lazy>(argument))
        return std::monostate{};
    lazy const &node = std::get<lazy>(argument);
    return detail::read_with_new_budget(
        node.top_level.encoded,
        [&node](detail::cursor, detail::budget &work) -> std::expected<comparable, error> {
            auto const [rest, found] = resolved_of(node, work);
            if (!rest) [[unlikely]]
                return std::unexpected(rest.kind());
            if (found.h.major == major_type::array || found.h.major == major_type::map)
                return std::uint64_t{found.h.argument};
            if (found.h.major != major_type::text_string)
                return std::monostate{};
            auto const [after, s] =
                lazy::read_from(found.source.encoded, found.content_at, work).take(found.h.argument);
            if (!after) [[unlikely]]
                return std::unexpected(after.kind());
            return std::uint64_t{s.count_if([](std::byte const octet) {
                return (std::to_integer<unsigned char>(octet) & rfc3629::following_octet_high_bits) !=
                       rfc3629::following_octet;
            })};
        });
}

inline std::expected<path::comparable, error> path::comparable_value(query_view const v,
                                                                     std::size_t const index,
                                                                     lazy const &current,
                                                                     lazy const &root)
{
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return std::unexpected(r.error());
    logical_expr const &e = v.expressions[index];
    switch (e.kind) {
    case logical_expr::kind::literal:
        return literal_of(v.keys, e);
    case logical_expr::kind::filter_query:
    case logical_expr::kind::count:
    case logical_expr::kind::value: {
        std::size_t const at = e.kind == logical_expr::kind::filter_query ? index : e.first;
        logical_expr const &q = v.expressions[at];
        if (q.relative && q.singular) {
            auto const node = walk_singular_query(v, parsed_query{0, q.first, q.second, true}, current);
            if (!node && !selects_nothing(node.error())) [[unlikely]]
                return std::unexpected(node.error());
            if (e.kind == logical_expr::kind::count)
                return std::uint64_t{node.has_value()};
            if (!node)
                return std::monostate{};
            return *node;
        }
        std::expected<std::vector<lazy>, error> relative;
        if (q.relative)
            relative = apply_segments(v, q.first, q.second, current, root);
        auto const &nodes = q.relative ? relative : v.absolute_nodelists[at];
        if (!nodes) [[unlikely]]
            return std::unexpected(nodes.error());
        if (e.kind == logical_expr::kind::count)
            return std::uint64_t{nodes->size()};
        if (nodes->size() != 1)
            return std::monostate{};
        return nodes->front();
    }
    case logical_expr::kind::length: {
        auto const argument = comparable_value(v, e.first, current, root);
        if (!argument) [[unlikely]]
            return argument;
        return length_of(*argument);
    }
    [[unlikely]] default:
        return std::unexpected(error::invalid_path);
    }
}

inline std::expected<bool, error> path::test_expression(query_view const v, std::size_t const index,
                                                            lazy const &current, lazy const &root)
{
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return std::unexpected(r.error());
    std::size_t at = index;
    while (v.expressions[at].kind == logical_expr::kind::logical_or || v.expressions[at].kind == logical_expr::kind::logical_and) {
        logical_expr const &chain = v.expressions[at];
        auto const left = test_expression(v, chain.first, current, root);
        if (!left || *left == (chain.kind == logical_expr::kind::logical_or))
            return left;
        at = chain.second;
    }
    logical_expr const &e = v.expressions[at];
    switch (e.kind) {
    case logical_expr::kind::logical_not: {
        auto const operand = test_expression(v, e.first, current, root);
        if (!operand) [[unlikely]]
            return operand;
        return !*operand;
    }
    case logical_expr::kind::filter_query: {
        std::expected<std::vector<lazy>, error> relative;
        if (e.relative)
            relative = apply_segments(v, e.first, e.second, current, root);
        auto const &nodes = e.relative ? relative : v.absolute_nodelists[at];
        if (!nodes) [[unlikely]]
            return std::unexpected(nodes.error());
        return !nodes->empty();
    }
    case logical_expr::kind::comparison:
        break;
    [[unlikely]] default:
        return std::unexpected(error::invalid_path);
    }
    auto const a = comparable_value(v, e.first, current, root);
    if (!a) [[unlikely]]
        return std::unexpected(a.error());
    auto const b = comparable_value(v, e.second, current, root);
    if (!b) [[unlikely]]
        return std::unexpected(b.error());
    return compared(e.op, *a, *b);
}

inline std::expected<void, error> path::collected_nodes::apply_selector(query_view const v, selector const &s,
                                                                       lazy const &node, lazy const &root)
{
    std::size_t const limit = root.top_level.encoded.size();
    auto const append = [this, limit](lazy const &l) -> std::expected<bool, error> {
        if (nodes.size() >= limit) [[unlikely]]
            return std::unexpected(error::nodelist_too_long);
        nodes.push_back(l);
        return true;
    };
    if (s.kind == selector::kind::key || s.kind == selector::kind::index) {
        auto const child = s.kind == selector::kind::index
                               ? select_index(node, s.index)
                               : find_key(node, lazy::substr(v.keys, s.key_at, s.key_size));
        if (child) {
            if (auto const r = append(*child); !r) [[unlikely]]
                return std::unexpected(r.error());
            return {};
        }
        if (!selects_nothing(child.error())) [[unlikely]]
            return std::unexpected(child.error());
        return {};
    }
    auto const walked = s.kind != selector::kind::slice
                            ? for_each_child(node, [&](lazy const &child) -> std::expected<bool, error> {
                                  if (s.kind == selector::kind::filter) {
                                      auto const tested = test_expression(v, s.expression, child, root);
                                      if (!tested) [[unlikely]]
                                          return std::unexpected(tested.error());
                                      if (!*tested)
                                          return true;
                                  }
                                  return append(child);
                              })
                            : for_each_sliced(node, s, append);
    if (!walked) [[unlikely]]
        return std::unexpected(walked.error());
    return {};
}

inline std::expected<void, error> path::collected_nodes::apply_segment(query_view const v, segment const &s,
                                                                      lazy const &node, lazy const &root)
{
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return std::unexpected(r.error());
    for (selector const &each : v.selectors.subspan(s.selector_at, s.selector_count))
        if (auto const r = apply_selector(v, each, node, root); !r) [[unlikely]]
            return r;
    if (!s.descendant)
        return {};
    collected_nodes children;
    selector const wildcard{selector::kind::wildcard, 0, 0, 0, std::nullopt, std::nullopt, 1, 0};
    if (auto const r = children.apply_selector(v, wildcard, node, root); !r) [[unlikely]]
        return r;
    for (lazy const &child : children.nodes)
        if (auto const r = apply_segment(v, s, child, root); !r) [[unlikely]]
            return r;
    return {};
}

inline std::expected<std::vector<lazy>, error> path::apply_segments(query_view const v,
                                                                        std::size_t const segment_at,
                                                                        std::size_t const segment_count,
                                                                        lazy const &start, lazy const &root)
{
    std::vector<lazy> nodes{start};
    collected_nodes next;
    for (segment const &s : v.segments.subspan(segment_at, segment_count)) {
        next.nodes.clear();
        for (lazy const &node : nodes)
            if (auto const r = next.apply_segment(v, s, node, root); !r) [[unlikely]]
                return std::unexpected(r.error());
        std::swap(nodes, next.nodes);
    }
    return nodes;
}

inline std::expected<lazy, error> path::walk_singular_query(query_view const v, parsed_query const &top,
                                                                lazy const &root)
{
    root.throw_logic_error_if_no_top_level("cbor::lazy::at_path: the lazy holds no top-level item");
    lazy node = root;
    for (segment const &s : v.segments.subspan(top.segment_at, top.segment_count)) {
        selector const &each = v.selectors[s.selector_at];
        auto const child = each.kind == selector::kind::index
                               ? select_index(node, each.index)
                               : find_key(node, lazy::substr(v.keys, each.key_at, each.key_size));
        if (!child) [[unlikely]]
            return std::unexpected(child.error());
        node = *child;
    }
    return node;
}

inline std::expected<std::vector<lazy>, error> path::walk_query(query_view const v,
                                                                    parsed_query const &top, lazy const &root)
{
    root.throw_logic_error_if_no_top_level("cbor::at_path: the lazy holds no top-level item");
    std::vector<std::expected<std::vector<lazy>, error>> absolute_nodelists(v.expressions.size());
    query_view const with_nodelists{v.segments, v.selectors, v.expressions, v.keys, absolute_nodelists};
    for (std::size_t i = 0; i < v.expressions.size(); ++i)
        if (v.expressions[i].kind == logical_expr::kind::filter_query && !v.expressions[i].relative)
            absolute_nodelists[i] =
                apply_segments(with_nodelists, v.expressions[i].first, v.expressions[i].second, root, root);
    return apply_segments(with_nodelists, top.segment_at, top.segment_count, root, root);
}

template <fixed_string Path>
constexpr auto const &path::compiled_of()
{
    constexpr auto sizes = [] {
        auto const parsed = *parse_query(Path.view());
        return std::array{parsed.segments.size(), parsed.selectors.size(), parsed.expressions.size(),
                          parsed.keys.size()};
    }();
    constexpr std::size_t segments = std::get<0>(sizes);
    constexpr std::size_t selectors = std::get<1>(sizes);
    constexpr std::size_t expressions = std::get<2>(sizes);
    constexpr std::size_t keys = std::get<3>(sizes);
    static constexpr auto compiled = [] {
        auto const parsed = *parse_query(Path.view());
        std::tuple<std::array<segment, segments>, std::array<selector, selectors>,
                   std::array<logical_expr, expressions>, std::array<char, keys>, parsed_query>
            c{};
        std::ranges::copy(parsed.segments, std::get<0>(c).begin());
        std::ranges::copy(parsed.selectors, std::get<1>(c).begin());
        std::ranges::copy(parsed.expressions, std::get<2>(c).begin());
        std::ranges::copy(parsed.keys, std::get<3>(c).begin());
        std::get<4>(c) = parsed.top;
        return c;
    }();
    return compiled;
}

template <fixed_string Path, class Walk>
auto path::apply_compiled(Walk const &walk)
{
    constexpr auto const &compiled = compiled_of<Path>();
    return walk(query_view{std::get<0>(compiled),
                           std::get<1>(compiled),
                           std::get<2>(compiled),
                           std::string_view(std::get<3>(compiled)),
                           {}},
                std::get<4>(compiled));
}

inline lazy path::literal_of(std::string_view const keys, logical_expr const &e)
{
    return lazy{lazy::top_level_item{
                    std::shared_ptr<void const>{},
                    detail::dom::decoder::self_described_cbor_content(lazy::substr(keys, e.first, e.second))},
                0,
                {}};
}

constexpr bool path::selects_nothing(error const e)
{
    return e == error::not_indexable || e == error::index_out_of_bounds || e == error::key_not_found;
}

inline detail::taken<lazy::resolved> path::resolved_of(lazy const &node, detail::budget &work)
{
    node.throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    if (node.typed_array_tag != 0)
        return lazy::resolve(node, work);
    return lazy::resolve_container(node.top_level, node.offset, work);
}

inline std::expected<std::optional<path::exact_number>, error> path::number_in(lazy const &node)
{
    return detail::read_with_new_budget(
        node.top_level.encoded,
        [&node](detail::cursor, detail::budget &work) -> std::expected<std::optional<exact_number>, error> {
            auto const [rest, found] = resolved_of(node, work);
            if (!rest) [[unlikely]]
                return std::unexpected(rest.kind());
            auto const [folded, h] = integer_of(found, work);
            if (!folded) [[unlikely]]
                return std::unexpected(folded.kind());
            if (h.major != major_type::unsigned_integer && h.major != major_type::negative_integer &&
                !detail::heads::is_floating_point(h.major, h.info))
                return std::nullopt;
            return number_of(h);
        });
}

inline std::expected<bool, error> path::compared(comparison_op const op, comparable const &a, comparable const &b)
{
    auto const order = [](comparable const &x,
                          comparable const &y) -> std::expected<std::partial_ordering, error> {
        auto const number = [](comparable const &c) -> std::expected<std::optional<exact_number>, error> {
            if (std::holds_alternative<std::uint64_t>(c))
                return exact_number{false, true, false, std::get<std::uint64_t>(c), 0.0};
            return number_in(std::get<lazy>(c));
        };
        auto const m = number(x);
        if (!m) [[unlikely]]
            return std::unexpected(m.error());
        auto const n = number(y);
        if (!n) [[unlikely]]
            return std::unexpected(n.error());
        if (!*m || !*n)
            return std::partial_ordering::unordered;
        return compare_numbers(**m, **n);
    };
    auto const equal = [&]() -> std::expected<bool, error> {
        if (std::holds_alternative<std::monostate>(a) || std::holds_alternative<std::monostate>(b))
            return std::holds_alternative<std::monostate>(a) && std::holds_alternative<std::monostate>(b);
        if (std::holds_alternative<lazy>(a) && std::holds_alternative<lazy>(b))
            return value_equal(std::get<lazy>(a), std::get<lazy>(b));
        auto const o = order(a, b);
        if (!o) [[unlikely]]
            return std::unexpected(o.error());
        return *o == 0;
    };
    auto const less = [&](comparable const &x, comparable const &y) -> std::expected<bool, error> {
        if (std::holds_alternative<std::monostate>(x) || std::holds_alternative<std::monostate>(y))
            return false;
        if (std::holds_alternative<lazy>(x) && std::holds_alternative<lazy>(y))
            return value_less(std::get<lazy>(x), std::get<lazy>(y));
        auto const o = order(x, y);
        if (!o) [[unlikely]]
            return std::unexpected(o.error());
        return *o < 0;
    };
    auto const either = [](std::expected<bool, error> const &x, auto const &y) -> std::expected<bool, error> {
        if (!x || *x)
            return x;
        return y();
    };
    switch (op) {
    case comparison_op::equal:
        return equal();
    case comparison_op::not_equal: {
        auto const r = equal();
        if (!r) [[unlikely]]
            return r;
        return !*r;
    }
    case comparison_op::less:
        return less(a, b);
    case comparison_op::less_equal:
        return either(less(a, b), equal);
    case comparison_op::greater:
        return less(b, a);
    case comparison_op::greater_equal:
        return either(less(b, a), equal);
    }
    return false;
}

template <class F>
std::expected<bool, error> path::for_each_child(lazy const &node, F const &f)
{
    node.throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    auto const found = node.resolve_or_error();
    if (!found) [[unlikely]]
        return std::unexpected(found.error());
    lazy const content{found->source, std::to_underlying(found->item_at), {}};
    if (found->h.major == major_type::array || detail::heads::is_typed_array(found->h)) {
        auto const elements = content.elements_or_error();
        if (!elements) [[unlikely]]
            return std::unexpected(elements.error());
        for (auto i = elements->begin(); i != elements->end(); ++i) {
            auto const element = i.element_or_error();
            if (!element) [[unlikely]]
                return std::unexpected(element.error());
            if (auto const r = f(*element); !r || !*r)
                return r;
        }
    } else if (found->h.major == major_type::map) {
        auto const entries = content.entries_or_error();
        if (!entries) [[unlikely]]
            return std::unexpected(entries.error());
        for (auto i = entries->begin(); i != entries->end(); ++i) {
            auto const entry = i.entry_or_error();
            if (!entry) [[unlikely]]
                return std::unexpected(entry.error());
            if (auto const r = f(entry->second); !r || !*r)
                return r;
        }
    }
    return true;
}

template <class F>
std::expected<bool, error> path::for_each_sliced(lazy const &node, selector const &s, F const &f)
{
    node.throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    auto const found = node.resolve_or_error();
    if (!found) [[unlikely]]
        return std::unexpected(found.error());
    if (s.step == 0 || (found->h.major != major_type::array && !detail::heads::is_typed_array(found->h)))
        return true;
    lazy const content{found->source, std::to_underlying(found->item_at), {}};
    auto const elements = content.elements_or_error();
    if (!elements) [[unlikely]]
        return std::unexpected(elements.error());
    auto const len = static_cast<std::int64_t>(elements->size());
    auto const normalize = [len](std::int64_t const i) { return i >= 0 ? i : len + i; };
    std::int64_t const start = normalize(s.start.value_or(s.step >= 0 ? 0 : len - 1));
    std::int64_t const end = s.end ? normalize(*s.end) : (s.step >= 0 ? len : -1);
    if (s.step > 0) {
        std::int64_t const lower = std::min(std::max(start, std::int64_t{0}), len);
        std::int64_t const upper = std::min(std::max(end, std::int64_t{0}), len);
        std::int64_t i = 0;
        for (auto at = elements->begin(); at != elements->end(); ++at) {
            auto const element = at.element_or_error();
            if (!element) [[unlikely]]
                return std::unexpected(element.error());
            if (lower <= i && i < upper && (i - lower) % s.step == 0)
                if (auto const r = f(*element); !r || !*r)
                    return r;
            ++i;
        }
        return true;
    }
    std::vector<lazy> children;
    for (auto at = elements->begin(); at != elements->end(); ++at) {
        auto const element = at.element_or_error();
        if (!element) [[unlikely]]
            return std::unexpected(element.error());
        children.push_back(*element);
    }
    std::int64_t const upper = std::min(std::max(start, std::int64_t{-1}), len - 1);
    std::int64_t const lower = std::min(std::max(end, std::int64_t{-1}), len - 1);
    for (std::int64_t i = upper; lower < i; i += s.step)
        if (auto const r = f(children[static_cast<std::size_t>(i)]); !r || !*r)
            return r;
    return true;
}

template <fixed_string Path, std::size_t Index>
consteval std::uint64_t path::nodes_that_decide()
{
    for (logical_expr const &e : std::get<2>(compiled_of<Path>())) {
        if (e.kind == logical_expr::kind::count && e.first == Index)
            return std::numeric_limits<std::uint64_t>::max();
        if ((e.kind == logical_expr::kind::value || e.kind == logical_expr::kind::length) && e.first == Index)
            return nodes_that_decide_value;
        if (e.kind == logical_expr::kind::comparison && (e.first == Index || e.second == Index))
            return nodes_that_decide_value;
    }
    return nodes_that_decide_existence;
}

template <fixed_string Path, std::size_t First, std::size_t End>
std::expected<lazy, error> path::generated_singular(lazy const &current)
{
    constexpr auto const &q = compiled_of<Path>();
    std::expected<lazy, error> node = current;
    auto const step = [&]<std::size_t I>() {
        constexpr selector s = std::get<1>(q)[std::get<0>(q)[First + I].selector_at];
        if constexpr (s.kind == selector::kind::index)
            node = select_index(*node, s.index);
        else
            node = find_key(*node, lazy::substr(std::string_view(std::get<3>(q)), s.key_at, s.key_size));
        return node.has_value();
    };
    [[maybe_unused]] bool const walked = [&]<std::size_t... I>(std::index_sequence<I...>) {
        return (step.template operator()<I>() && ...);
    }(std::make_index_sequence<End - First>{});
    return node;
}

template <fixed_string Path, std::size_t Index, std::uint64_t Limit>
std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error>
path::generated_query(lazy const &start, lazy const &root, std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> const absolutes)
{
    constexpr logical_expr e = std::get<2>(compiled_of<Path>())[Index];
    std::pair<std::uint64_t, std::optional<lazy>> counted{0, std::nullopt};
    if constexpr (e.second == 0) {
        counted = {1, start};
    } else {
        std::array<std::size_t, e.second> counts{};
        auto const r = generated_segment<Path, e.first, e.first + e.second, e.second>(
            start, root, absolutes, counts, [&counted](lazy const &node) -> std::expected<bool, error> {
                if (counted.first == 0)
                    counted.second = node;
                ++counted.first;
                return counted.first < Limit;
            });
        if (!r) [[unlikely]]
            return std::unexpected(r.error());
    }
    return counted;
}

template <fixed_string Path, std::size_t Index>
std::expected<path::comparable, error> path::generated_operand(lazy const &current, lazy const &root,
                                                               std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> const absolutes)
{
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return std::unexpected(r.error());
    constexpr auto const &q = compiled_of<Path>();
    constexpr logical_expr e = std::get<2>(q)[Index];
    if constexpr (e.kind == logical_expr::kind::literal) {
        return literal_of(std::string_view(std::get<3>(q)), e);
    } else if constexpr (e.kind == logical_expr::kind::length) {
        auto const argument = generated_operand<Path, e.first>(current, root, absolutes);
        if (!argument) [[unlikely]]
            return argument;
        return length_of(*argument);
    } else {
        constexpr std::size_t at = e.kind == logical_expr::kind::filter_query ? Index : e.first;
        constexpr logical_expr query = std::get<2>(q)[at];
        if constexpr (query.relative && query.singular) {
            auto const node = generated_singular<Path, query.first, query.first + query.second>(current);
            if (!node && !selects_nothing(node.error())) [[unlikely]]
                return std::unexpected(node.error());
            if constexpr (e.kind == logical_expr::kind::count)
                return std::uint64_t{node.has_value()};
            if (!node)
                return std::monostate{};
            return *node;
        } else {
            auto const counted = [&] {
                if constexpr (query.relative && e.kind == logical_expr::kind::count)
                    return generated_query<Path, at, std::numeric_limits<std::uint64_t>::max()>(current, root,
                                                                                                absolutes);
                else if constexpr (query.relative)
                    return generated_query<Path, at, nodes_that_decide_value>(current, root, absolutes);
                else
                    return absolutes[at];
            }();
            if (!counted) [[unlikely]]
                return std::unexpected(counted.error());
            if constexpr (e.kind == logical_expr::kind::count)
                return counted->first;
            if (counted->first != 1)
                return std::monostate{};
            return *counted->second;
        }
    }
}

template <fixed_string Path, std::size_t Index>
std::expected<bool, error> path::generated_test(lazy const &current, lazy const &root, std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> const absolutes)
{
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return std::unexpected(r.error());
    constexpr auto const &q = compiled_of<Path>();
    constexpr logical_expr e = std::get<2>(q)[Index];
    if constexpr (e.kind == logical_expr::kind::logical_or || e.kind == logical_expr::kind::logical_and) {
        auto const left = generated_test<Path, e.first>(current, root, absolutes);
        if (!left || *left == (e.kind == logical_expr::kind::logical_or))
            return left;
        return generated_test<Path, e.second>(current, root, absolutes);
    } else if constexpr (e.kind == logical_expr::kind::logical_not) {
        auto const operand = generated_test<Path, e.first>(current, root, absolutes);
        if (!operand) [[unlikely]]
            return operand;
        return !*operand;
    } else if constexpr (e.kind == logical_expr::kind::filter_query && e.relative && e.singular) {
        auto const node = generated_singular<Path, e.first, e.first + e.second>(current);
        if (node)
            return true;
        if (!selects_nothing(node.error())) [[unlikely]]
            return std::unexpected(node.error());
        return false;
    } else if constexpr (e.kind == logical_expr::kind::filter_query) {
        auto const counted = [&] {
            if constexpr (e.relative)
                return generated_query<Path, Index, nodes_that_decide_existence>(current, root, absolutes);
            else
                return absolutes[Index];
        }();
        if (!counted) [[unlikely]]
            return std::unexpected(counted.error());
        return counted->first != 0;
    } else {
        auto const a = generated_operand<Path, e.first>(current, root, absolutes);
        if (!a) [[unlikely]]
            return std::unexpected(a.error());
        auto const b = generated_operand<Path, e.second>(current, root, absolutes);
        if (!b) [[unlikely]]
            return std::unexpected(b.error());
        return compared(e.op, *a, *b);
    }
}

template <fixed_string Path, std::size_t Segment, std::size_t Selector, std::size_t End, std::size_t Count, class F>
std::expected<bool, error> path::generated_selector(lazy const &node, lazy const &root, std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> const absolutes,
                                                    std::span<std::size_t, Count> const counts, F const &f)
{
    constexpr auto const &q = compiled_of<Path>();
    constexpr selector s = std::get<1>(q)[Selector];
    auto const down = [&](lazy const &child) -> std::expected<bool, error> {
        std::size_t &count = counts[Segment - (End - Count)];
        if (count >= root.top_level.encoded.size()) [[unlikely]]
            return std::unexpected(error::nodelist_too_long);
        ++count;
        if constexpr (Segment + 1 == End)
            return f(child);
        else
            return generated_segment<Path, Segment + 1, End, Count>(child, root, absolutes, counts, f);
    };
    if constexpr (s.kind == selector::kind::slice) {
        return for_each_sliced(node, s, down);
    } else if constexpr (s.kind == selector::kind::key || s.kind == selector::kind::index) {
        auto const child = [&] {
            if constexpr (s.kind == selector::kind::index)
                return select_index(node, s.index);
            else
                return find_key(node, lazy::substr(std::string_view(std::get<3>(q)), s.key_at, s.key_size));
        }();
        if (child)
            return down(*child);
        if (!selects_nothing(child.error())) [[unlikely]]
            return std::unexpected(child.error());
        return true;
    } else {
        return for_each_child(node, [&](lazy const &child) -> std::expected<bool, error> {
            if constexpr (s.kind == selector::kind::filter) {
                auto const tested = generated_test<Path, s.expression>(child, root, absolutes);
                if (!tested) [[unlikely]]
                    return std::unexpected(tested.error());
                if (!*tested)
                    return true;
            }
            return down(child);
        });
    }
}

template <fixed_string Path, std::size_t Segment, std::size_t End, std::size_t Count, class F>
std::expected<bool, error> path::generated_segment(lazy const &node, lazy const &root, std::span<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error> const> const absolutes,
                                                   std::span<std::size_t, Count> const counts, F const &f)
{
    if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
        return std::unexpected(r.error());
    constexpr segment s = std::get<0>(compiled_of<Path>())[Segment];
    std::expected<bool, error> r = true;
    [[maybe_unused]] bool const applied = [&]<std::size_t... J>(std::index_sequence<J...>) {
        return (((r = generated_selector<Path, Segment, s.selector_at + J, End, Count>(node, root, absolutes, counts, f))
                     .has_value() &&
                 *r) &&
                ...);
    }(std::make_index_sequence<s.selector_count>{});
    if constexpr (s.descendant) {
        if (!r || !*r)
            return r;
        return for_each_child(node, [&](lazy const &child) {
            return generated_segment<Path, Segment, End, Count>(child, root, absolutes, counts, f);
        });
    } else {
        return r;
    }
}

template <fixed_string Path>
std::expected<std::vector<lazy>, error> path::generated_walk(lazy const &root)
{
    root.throw_logic_error_if_no_top_level("cbor::at_path: the lazy holds no top-level item");
    constexpr auto const &q = compiled_of<Path>();
    constexpr parsed_query top = std::get<4>(q);
    constexpr std::size_t expressions = std::get<2>(q).size();
    std::array<std::expected<std::pair<std::uint64_t, std::optional<lazy>>, error>, expressions> absolutes{};
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        [[maybe_unused]] auto const step = [&]<std::size_t J>() {
            constexpr logical_expr e = std::get<2>(q)[J];
            if constexpr (e.kind == logical_expr::kind::filter_query && !e.relative)
                absolutes[J] = generated_query<Path, J, nodes_that_decide<Path, J>()>(root, root, absolutes);
        };
        (step.template operator()<I>(), ...);
    }(std::make_index_sequence<expressions>{});
    std::vector<lazy> nodes;
    if constexpr (top.segment_count == 0) {
        nodes.push_back(root);
    } else {
        std::array<std::size_t, top.segment_count> counts{};
        auto const r = generated_segment<Path, top.segment_at, top.segment_at + top.segment_count, top.segment_count>(
            root, root, absolutes, counts, [&nodes](lazy const &node) -> std::expected<bool, error> {
                nodes.push_back(node);
                return true;
            });
        if (!r) [[unlikely]]
            return std::unexpected(r.error());
    }
    return nodes;
}

template <fixed_string Path>
class is_singular_query
    : public std::bool_constant<
          [] {
    auto const q = path::parse_query(Path.view());
    return q.has_value() && q->top.singular;
}()>
{
};

template <fixed_string Path, class T>
    requires(is_singular_query_v<Path> && scalar_result<T>)
result<T> at_path(std::string_view const encoded)
{
    return result<T>(path::walk_query<Path, T>(encoded));
}

template <fixed_string Path, class T, borrowed_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> at_path(std::shared_ptr<void const> owner, Encoded const &encoded)
{
    detail::validity::throw_logic_error_if_empty(
        owner, "cbor::at_path: the owner of the encoded data item is empty");
    return result<ref<T>>(path::walk_query<Path, T>(std::move(owner), detail::chars_of(encoded)));
}

template <fixed_string Path, class T, owning_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> at_path(std::shared_ptr<Encoded const> owner)
{
    detail::validity::throw_logic_error_if_null(owner, "cbor::at_path: the encoded data item is null");
    std::string_view const bytes = detail::chars_of(*owner);
    return at_path<Path, T>(std::move(owner), bytes);
}

template <fixed_string Path, class T, owning_range_of_bytes Encoded>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> at_path(Encoded &&encoded)
{
    return at_path<Path, T>(std::make_shared<Encoded const>(std::move(encoded)));
}

template <fixed_string Path, copied_value T>
    requires is_singular_query_v<Path>
result<T> at_path(std::basic_string_view<char> const encoded)
{
    using view = std::conditional_t<std::same_as<T, std::string>, std::string_view, std::span<std::byte const>>;
    auto const found = path::walk_query<Path, view>(encoded);
    if (!found) [[unlikely]]
        return result<T>(std::unexpect, found.error());
    return result<T>(std::in_place, found->begin(), found->end());
}

template <fixed_string Path>
    requires is_valid_path_v<Path>
result<lazy> lazy::at_path() const
{
    static_assert(path::parse_query(Path.view())->top.singular,
                  "cbor::lazy::at_path: the path is not a singular query (RFC 9535 2.3.5.1); cbor::nodelist "
                  "as the result type reads its nodelist");
    return result<lazy>(path::apply_compiled<Path>(
        [this](path::query_view const v, path::parsed_query const &top) {
            return path::walk_singular_query(v, top, *this);
        }));
}

template <fixed_string Path, std::same_as<nodelist> T>
    requires is_valid_path_v<Path>
result<nodelist> lazy::at_path() const
{
    return result<nodelist>(path::generated_walk<Path>(*this));
}

template <fixed_string Path, class T>
    requires(is_singular_query_v<Path> && scalar_result<T>)
result<T> lazy::at_path() const
{
    return result<T>(path::walk_query<Path, T>(*this));
}

template <fixed_string Path, class T>
    requires(is_singular_query_v<Path> && view_result<T>)
result<ref<T>> lazy::at_path() const
{
    return result<ref<T>>(path::walk_owned_query<Path, T>(*this));
}

template <class E>
    requires is_path_query_v<E>
result<typename E::result_type> lazy::at_path(E const &e) const
{
    return path::apply_query(e, *this);
}

}
