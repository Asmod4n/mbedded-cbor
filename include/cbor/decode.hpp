/**
 * @file
 * Decodes the first CBOR data item in a buffer into a tree in the form
 * of the yyjson DOM: a node of 16 bytes, all nodes of a tree in one
 * array, each container followed by its descendants and holding the
 * distance to its next sibling, and one copy of the input that the
 * strings index into. A cbor::item is the tree and the index of a node. Decodes a bignum that
 * fits in 64 bits as an integer. Decodes the content of a tag 24 as one
 * more data item. decode_cycles also resolves tags 28 and 29 of the
 * value-sharing registration.
 * https://www.rfc-editor.org/rfc/rfc8949
 * http://cbor.schmorp.de/value-sharing
 * https://github.com/ibireme/yyjson
 */
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <iterator>
#include <memory>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "core.hpp"
#include "error.hpp"
#include "head.hpp"
#include "ieee754.hpp"
#include "item.hpp"
#include "padded_string.hpp"
#include "ref.hpp"
#include "result.hpp"
#include "rfc8949.hpp"
#include "shared.hpp"
#include "validity.hpp"

namespace cbor
{

namespace detail
{

struct tree_owner {
    std::unique_ptr<tree> owned;

    void operator()(item const *) const noexcept
    {
    }

    static owning<item> tree_owned(std::unique_ptr<tree> decoded)
    {
        item const *const root = &decoded->root;
        return owning<item>(std::shared_ptr<item const>(root, tree_owner{std::move(decoded)}));
    }

    static tree const *tree_of(item const x)
    {
        return x.owner;
    }

    static std::size_t index_of(item const x)
    {
        return x.index;
    }

    static item item_at(tree const &of, std::size_t const at)
    {
        return {&of, at};
    }

    static tree const &tree_found(owning<item> const &held, char const *const what)
    {
        tree_owner const *const owner = std::get_deleter<tree_owner>(held.held);
        detail::validity::throw_logic_error_if(owner == nullptr || owner->owned == nullptr, what);
        return *owner->owned;
    }
};

namespace dom
{

class decoder
{
    using heads = detail::heads;
    using validity = detail::validity;

public:
    static constexpr std::size_t max_nesting_depth = 1024;

    static std::expected<void, error> check_nesting_depth(std::size_t const open_containers)
    {
        if (open_containers >= max_nesting_depth) [[unlikely]]
            return std::unexpected(error::nesting_depth_exceeded);
        return {};
    }

    static std::expected<void, error> check_input_size(std::size_t const size)
    {
        if (std::cmp_greater_equal(size, kind::high_bound)) [[unlikely]]
            return std::unexpected(error::value_too_large);
        return {};
    }

    static void set_integer(node &x, major_type const major, std::uint8_t const info, std::uint64_t const argument)
    {
        if (major == major_type::unsigned_integer) {
            x.m_tag = kind::word(0, info, kind::type_number | kind::subtype_uint);
            x.m_value = argument;
        } else if (argument <= std::uint64_t{std::numeric_limits<std::int64_t>::max()}) {
            x.m_tag = kind::word(0, info, kind::type_number | kind::subtype_sint);
            x.m_value = ~argument;
        } else {
            x.m_tag = kind::word(0, info, kind::type_number | kind::subtype_negative);
            x.m_value = argument;
        }
    }

    static void set_float(node &x, std::uint8_t const info, double const value)
    {
        x.m_tag = kind::word(0, info,
                             static_cast<std::uint8_t>(
                                 kind::type_number | kind::subtype_real |
                                 (info - std::to_underlying(rfc8949::simple_information::half_precision_float))
                                     << kind::width_bit));
        x.m_value = std::bit_cast<std::uint64_t>(value);
    }

    static void set_literal(node &x, simple_value const value)
    {
        switch (value) {
        case simple_value::false_value:
            x.m_tag = kind::word(0, std::to_underlying(value), kind::type_bool | kind::subtype_false);
            return;
        case simple_value::true_value:
            x.m_tag = kind::word(0, std::to_underlying(value), kind::type_bool | kind::subtype_true);
            return;
        case simple_value::null:
            x.m_tag = kind::word(0, std::to_underlying(value), kind::type_null);
            return;
        case simple_value::undefined:
            x.m_tag = kind::word(0, std::to_underlying(value), kind::type_null | kind::subtype_undefined);
            return;
        }
    }

    static std::uint64_t high_of(node const &x)
    {
        return kind::high_of(x.m_tag);
    }

    static void set_container(node &x, std::uint64_t const count, std::uint8_t const info, std::uint8_t const type,
                              std::size_t const ofs)
    {
        x.m_tag = kind::word(count, info, type);
        x.m_value = ofs;
    }

    static void set_type(node &x, std::uint8_t const type)
    {
        x.m_tag = kind::word(0, 0, type);
    }

    static std::uint8_t type_of(node const &x)
    {
        return static_cast<std::uint8_t>(x.m_tag & kind::type_mask);
    }

    static void set_open_count(node &x, std::size_t const count)
    {
        x.m_tag = kind::word(count, 0, type_of(x));
    }

    static std::size_t ofs_of(node const &x)
    {
        return static_cast<std::size_t>(x.m_value);
    }

    static void set_ofs(node &x, std::size_t const ofs)
    {
        x.m_value = ofs;
    }

private:
    struct frame {
        std::size_t at;
        std::uint64_t left;
    };

    struct embedded_item {
        cursor content;
        std::size_t first;
        std::size_t size;
        std::size_t tagged;
        std::size_t depth;
    };

    struct open_mark {
        std::uint64_t index;
        std::size_t target;
    };

    static major_type major_type_of(node const &x)
    {
        return heads::major_type_of(x.type());
    }

    [[gnu::noinline]] static std::expected<void, error> check_typed_array_content(std::uint64_t const tag,
                                                                                  node const &content)
    {
        major_type const m = major_type_of(content);
        return validity::check_typed_array_content(
            tag, m, m == major_type::byte_string ? kind::high_of(content.m_tag) : std::uint64_t{});
    }

    static error argument_limit_exceeded(head const h) noexcept
    {
        return validity::check_argument<true>(static_cast<major_type>(h.major()), h.argument)
            .error_or(error{});
    }

    static bool starts_with_definite_byte_string(cursor const &c) noexcept
    {
        fixed<head::initial_byte_size> first;
        if (!c.peek(first)) [[unlikely]]
            return false;
        head const h{0, std::to_integer<std::uint8_t>(first.byte<0>())};
        return h.major() == head::major_byte_string && h.info() <= head::eight_byte_argument;
    }

    static bool is_tag_of_byte_string(std::uint64_t const tag) noexcept
    {
        return tag == std::to_underlying(rfc8949::tag_number::unsigned_bignum) ||
               tag == std::to_underlying(rfc8949::tag_number::negative_bignum) ||
               tag == std::to_underlying(rfc8949::tag_number::encoded_cbor_data_item);
    }

    struct marks_table {
        std::size_t marks = 0;
        std::size_t marked = 0;
        std::vector<open_mark> open;

        void open_marks_of(std::size_t const target)
        {
            for (std::size_t i = 0; i < marked; ++i)
                open.push_back({marks + i, target});
            marks += marked;
            marked = 0;
        }

        void close_marks_of(std::size_t const target)
        {
            if (!open.empty()) [[unlikely]] {
                auto const closed = std::ranges::remove(open, target, &open_mark::target);
                open.erase(closed.begin(), closed.end());
            }
        }

        void close_marks_of_scalar()
        {
            marks += marked;
            marked = 0;
        }
    };

    struct sharedref {
        head index;
        std::size_t target;
    };

    [[gnu::noinline]] static taken<sharedref> decode_sharedref(cursor c, marks_table &table)
    {
        auto [rest, h] = read_head(std::move(c));
        if (!rest) [[unlikely]]
            return {std::move(rest), sharedref{}};
        if (error const exceeded = argument_limit_exceeded(h); exceeded != error{}) [[unlikely]]
            return {cursor::fail(exceeded), sharedref{}};
        if (error const inadmissible =
                validity::check_tag_content(std::to_underlying(rfc8949::tag_number::sharedref),
                                            static_cast<major_type>(h.major()))
                    .error_or(error{});
            inadmissible != error{}) [[unlikely]]
            return {cursor::fail(inadmissible), sharedref{}};
        if (auto const index = value_sharing::check_sharedref_index(h.argument, table.marks); !index)
            [[unlikely]]
            return {cursor::fail(h.argument - table.marks < table.marked ? error::sharedref_not_defined
                                                                         : index.error()),
                    sharedref{}};
        auto const named = std::ranges::lower_bound(table.open, h.argument, {}, &open_mark::index);
        if (named == table.open.end() || named->index != h.argument) [[unlikely]]
            return {cursor::fail(error::sharedref_not_cyclic), sharedref{}};
        std::size_t const target = named->target;
        table.open_marks_of(target);
        return {std::move(rest), sharedref{h, target}};
    }

    struct items_decoder {
        value_block &block;
        std::vector<embedded_item> embedded;
        std::vector<tree::link> links;

        [[gnu::noinline]] static void mark_path(std::span<node> const v, std::span<frame const> const path)
        {
            for (frame const &f : path)
                v[f.at].m_tag |= kind::shared_flag;
        }

        static bool is_content_of_encoded_cbor_data_item(std::span<node const> const v,
                                                         std::span<frame const> const open_containers,
                                                         std::size_t const val)
        {
            if (open_containers.empty())
                return false;
            node const &above = v[open_containers.back().at];
            return open_containers.back().at + 1 == val && kind::is_extended(above, kind::extended_tag) &&
                   above.m_value == std::to_underlying(rfc8949::tag_number::encoded_cbor_data_item);
        }

        static void set_tag(node &x, head const tag, std::size_t const width)
        {
            x.m_tag = kind::word(width, static_cast<std::uint8_t>(tag.info()),
                                 kind::type_extended | kind::extended_tag);
            x.m_value = tag.argument;
        }

        [[gnu::noinline]] taken<std::size_t>
        decode_tagged_byte_string(cursor c, head const tag, std::size_t const val, std::size_t const at,
                                  std::size_t const size, std::size_t const open_containers)
        {
            static constexpr std::size_t integer_width = 1;
            static constexpr std::size_t tag_and_content_width = 2;
            std::span<node> const v = block.items;
            bool const is_embedded =
                tag.argument == std::to_underlying(rfc8949::tag_number::encoded_cbor_data_item);
            bool const too_deep = !check_nesting_depth(open_containers).has_value();
            if (is_embedded && too_deep) [[unlikely]]
                return {cursor::fail(error::nesting_depth_exceeded), 0};
            auto [rest, h] = read_head(std::move(c));
            error const exceeded = rest ? argument_limit_exceeded(h) : error{};
            if (!rest || exceeded != error{}) [[unlikely]] {
                if (too_deep) [[unlikely]]
                    return {cursor::fail(error::nesting_depth_exceeded), 0};
                return {rest ? cursor::fail(exceeded) : std::move(rest), 0};
            }
            std::size_t const first = at + (size - rest.left());
            node &content = v[val + 1];
            if (is_embedded) {
                auto [after, bytes_of_item] = std::move(rest).enter(h.argument);
                if (!after) [[unlikely]]
                    return {std::move(after), 0};
                embedded.push_back({std::move(bytes_of_item), first, static_cast<std::size_t>(h.argument),
                                    val, open_containers + 1});
                set_tag(v[val], tag, tag_and_content_width);
                content.m_tag = kind::word(h.argument, static_cast<std::uint8_t>(h.info()), kind::type_bytes);
                content.m_value = first;
                return {std::move(after), tag_and_content_width};
            }
            auto [after, magnitude] = std::move(rest).take(h.argument);
            if (!after) [[unlikely]]
                return {std::move(after), 0};
            if (std::uint64_t n = 0; magnitude.big_endian(n)) {
                set_integer(v[val],
                            tag.argument == std::to_underlying(rfc8949::tag_number::negative_bignum)
                                ? major_type::negative_integer
                                : major_type::unsigned_integer,
                            heads::preferred_argument_info(n), n);
                return {std::move(after), integer_width};
            }
            if (too_deep) [[unlikely]]
                return {cursor::fail(error::nesting_depth_exceeded), 0};
            set_tag(v[val], tag, tag_and_content_width);
            content.m_tag = kind::word(h.argument, static_cast<std::uint8_t>(h.info()), kind::type_bytes);
            content.m_value = first;
            return {std::move(after), tag_and_content_width};
        }

        template <bool Cycles>
        taken<std::size_t> decode_item(std::size_t const first, std::size_t const at, cursor c,
                                       std::size_t const depth, bool const one_item)
        {
            std::span<node> const v = block.items;
            std::size_t const size = c.left();
            std::vector<frame> open_containers;
            marks_table table;
            pending open;
            std::uint64_t left = 1;
            std::size_t val = first;
            for (;;) {
                auto [rest, h] = read_head(std::move(c));
                if (!rest) [[unlikely]]
                    return {std::move(rest), val};
                open.one_done();
                node &x = v[val];
                auto const major = static_cast<major_type>(h.major());
                auto const info = static_cast<std::uint8_t>(h.info());
                switch (major) {
                case major_type::unsigned_integer:
                case major_type::negative_integer:
                    set_integer(x, major, info, h.argument);
                    c = std::move(rest);
                    break;
                case major_type::byte_string:
                case major_type::text_string: {
                    if (error const exceeded = argument_limit_exceeded(h); exceeded != error{}) [[unlikely]]
                        return {cursor::fail(exceeded), val};
                    std::size_t const string_first = at + (size - rest.left());
                    if constexpr (Cycles) {
                        if (table.marked != 0 && major == major_type::byte_string &&
                            is_content_of_encoded_cbor_data_item(v, open_containers, val)) [[unlikely]] {
                            auto [after, bytes_of_item] = std::move(rest).enter(h.argument);
                            if (after) [[likely]]
                                embedded.push_back({std::move(bytes_of_item), string_first,
                                                    static_cast<std::size_t>(h.argument), val - 1,
                                                    depth + open_containers.size()});
                            c = std::move(after);
                        } else {
                            c = std::move(rest).skip(h.argument);
                        }
                    } else {
                        c = std::move(rest).skip(h.argument);
                    }
                    if (!c) [[unlikely]]
                        return {std::move(c), val};
                    x.m_tag =
                        kind::word(h.argument, info,
                                   major == major_type::text_string ? kind::type_text : kind::type_bytes);
                    x.m_value = string_first;
                    break;
                }
                case major_type::array:
                case major_type::map: {
                    if (error const exceeded = argument_limit_exceeded(h); exceeded != error{}) [[unlikely]]
                        return {cursor::fail(exceeded), val};
                    bool const fits = major == major_type::map ? open.add_pairs(h.argument, rest)
                                                               : open.add(h.argument, rest);
                    if (!fits) [[unlikely]]
                        return {cursor::fail(error::too_little_data), val};
                    x.m_tag = kind::word(h.argument, info,
                                         major == major_type::map ? kind::type_map : kind::type_array);
                    c = std::move(rest);
                    if (h.argument != 0) {
                        if (!check_nesting_depth(depth + open_containers.size())) [[unlikely]]
                            return {cursor::fail(error::nesting_depth_exceeded), val};
                        if constexpr (Cycles)
                            if (table.marked != 0) [[unlikely]]
                                table.open_marks_of(val);
                        open_containers.push_back({val, left});
                        left = validity::count_enclosed_data_items(major, h.argument);
                        ++val;
                        continue;
                    }
                    x.m_value = 1;
                    break;
                }
                case major_type::tag: {
                    if constexpr (Cycles) {
                        if (h.argument == std::to_underlying(rfc8949::tag_number::shareable)) [[unlikely]] {
                            if (!open.add(1, rest)) [[unlikely]]
                                return {cursor::fail(error::too_little_data), val};
                            ++table.marked;
                            c = std::move(rest);
                            continue;
                        }
                        if (h.argument == std::to_underlying(rfc8949::tag_number::sharedref)) [[unlikely]] {
                            auto [after, r] = decode_sharedref(std::move(rest), table);
                            if (!after) [[unlikely]]
                                return {std::move(after), val};
                            x.m_tag = kind::word(r.index.argument, static_cast<std::uint8_t>(r.index.info()),
                                                 kind::type_extended | kind::extended_shared_reference |
                                                     kind::shared_flag);
                            x.m_value = std::uint64_t{r.target} - std::uint64_t{val};
                            mark_path(v, open_containers);
                            c = std::move(after);
                            break;
                        }
                    }
                    if (is_tag_of_byte_string(h.argument) && starts_with_definite_byte_string(rest))
                        [[unlikely]] {
                        auto [after, width] = decode_tagged_byte_string(std::move(rest), h, val, at, size,
                                                                        depth + open_containers.size());
                        if (!after) [[unlikely]]
                            return {std::move(after), val};
                        val += width - 1;
                        c = std::move(after);
                        break;
                    }
                    if (!check_nesting_depth(depth + open_containers.size())) [[unlikely]]
                        return {cursor::fail(error::nesting_depth_exceeded), val};
                    if (!open.add(1, rest)) [[unlikely]]
                        return {cursor::fail(error::too_little_data), val};
                    if constexpr (Cycles)
                        if (table.marked != 0) [[unlikely]]
                            table.open_marks_of(val);
                    x.m_tag = kind::word(0, info,
                                         kind::type_extended | (validity::is_typed_array_tag(h.argument)
                                                                    ? kind::extended_typed_array
                                                                    : kind::extended_tag));
                    x.m_value = h.argument;
                    open_containers.push_back({val, left});
                    left = 1;
                    ++val;
                    c = std::move(rest);
                    continue;
                }
                case major_type::simple:
                    c = std::move(rest);
                    if (heads::is_floating_point(major, info)) {
                        set_float(x, info, ieee754::decode_float(info, h.argument));
                        break;
                    }
                    switch (info) {
                    case std::to_underlying(simple_value::false_value):
                    case std::to_underlying(simple_value::true_value):
                    case std::to_underlying(simple_value::null):
                    case std::to_underlying(simple_value::undefined):
                        set_literal(x, static_cast<simple_value>(info));
                        break;
                    default:
                        x.m_tag = kind::word(0, info, kind::type_extended | kind::extended_simple);
                        x.m_value = h.argument;
                        break;
                    }
                    break;
                }
                if constexpr (Cycles)
                    if (table.marked != 0) [[unlikely]]
                        table.close_marks_of_scalar();
                ++val;
                while (--left == 0) {
                    if (open_containers.empty()) {
                        if (one_item && c.left() != 0) [[unlikely]]
                            return {cursor::fail(error::syntax_error), val};
                        return {std::move(c), val};
                    }
                    frame const f = open_containers.back();
                    open_containers.pop_back();
                    left = f.left;
                    if constexpr (Cycles)
                        table.close_marks_of(f.at);
                    node &closed = v[f.at];
                    if ((closed.m_tag & kind::type_mask) != kind::type_extended) {
                        closed.m_value = val - f.at;
                        continue;
                    }
                    if (kind::is_extended(closed, kind::extended_typed_array)) [[unlikely]] {
                        if (auto const r = check_typed_array_content(closed.m_value, v[f.at + 1]); !r)
                            [[unlikely]]
                            return {cursor::fail(r.error()), val};
                    } else if (closed.m_value ==
                               std::to_underlying(rfc8949::tag_number::encoded_cbor_data_item)) [[unlikely]] {
                        if ((v[f.at + 1].m_tag & kind::type_mask) != kind::type_bytes)
                            links.push_back({f.at, tree::no_item});
                    }
                    closed.m_tag |= std::uint64_t{val - f.at} << kind::tag_bit;
                }
            }
        }
    };

    static void schedule(std::vector<embedded_item> &pending_items, std::vector<embedded_item> &found,
                         cursor const &after)
    {
        if (!after) [[unlikely]]
            pending_items.push_back({cursor::fail(after.kind()), 0, 0, 0, 0});
        std::ranges::move(found | std::views::reverse, std::back_inserter(pending_items));
        found.clear();
    }

    [[gnu::noinline]] static std::vector<tree::link> links_of(std::vector<tree::link> &links)
    {
        std::ranges::sort(links, {}, &tree::link::tagged);
        return std::move(links);
    }

    template <std::unsigned_integral Argument>
    static bool starts_with_self_described_cbor_tag(cursor const &c, unsigned const info) noexcept
    {
        fixed<head::initial_byte_size + sizeof(Argument)> wire;
        if (!c.peek(wire)) [[unlikely]]
            return false;
        head const h{
            wire.template part<head::initial_byte_size, sizeof(Argument)>().template big_endian<Argument>(),
            std::to_integer<std::uint8_t>(wire.template byte<0>())};
        return static_cast<major_type>(h.major()) == major_type::tag && h.info() == info &&
               validity::is_self_described_cbor_tag(h.argument);
    }

public:
    [[gnu::always_inline]] static std::string_view self_described_cbor_content(std::string_view const encoded) noexcept
    {
        return read_with_new_budget(encoded, [encoded] [[gnu::always_inline]] (cursor c, budget &) noexcept {
            fixed<head::initial_byte_size> first;
            if (!c.peek(first)) [[unlikely]]
                return encoded;
            constexpr unsigned tag = std::to_underlying(major_type::tag);
            std::uint8_t const initial = std::to_integer<std::uint8_t>(first.template byte<0>());
            if (initial < head::of(tag, head::two_byte_argument, 0).initial ||
                initial > head::of(tag, head::eight_byte_argument, 0).initial) [[likely]]
                return encoded;
            std::size_t tag_size = 0;
            if (starts_with_self_described_cbor_tag<std::uint16_t>(c, head::two_byte_argument))
                tag_size = head::initial_byte_size + sizeof(std::uint16_t);
            else if (starts_with_self_described_cbor_tag<std::uint32_t>(c, head::four_byte_argument))
                [[unlikely]]
                tag_size = head::initial_byte_size + sizeof(std::uint32_t);
            else if (starts_with_self_described_cbor_tag<std::uint64_t>(c, head::eight_byte_argument))
                [[unlikely]]
                tag_size = head::initial_byte_size + sizeof(std::uint64_t);
            cursor content = std::move(c).skip(tag_size);
            std::size_t const size = content.left();
            return std::move(content).take(size).value.text();
        });
    }

    template <bool Cycles>
    static std::expected<std::unique_ptr<tree>, error> decode(std::string_view const bytes)
    {
        std::size_t const size = bytes.size();
        if (size == 0) [[unlikely]]
            return std::unexpected(error::too_little_data);
        if (auto const r = check_input_size(size); !r) [[unlikely]]
            return std::unexpected(r.error());
        auto decoded = std::make_unique<tree>(value_block::allocated(size), padded_string(bytes),
                                              std::vector<tree::link>{});
        error const failure = read_with_new_budget(
            std::string_view(decoded->text), [&decoded](cursor c, budget &) -> error {
                items_decoder out{decoded->block, {}, {}};
                auto [after_outer, outer] = out.decode_item<Cycles>(0, 0, std::move(c), 0, false);
                if (out.embedded.empty() && out.links.empty() && after_outer) [[likely]] {
                    decoded->block.items.resize(outer);
                    return error{};
                }
                bool failed = !after_outer;
                std::size_t written = failed ? 0 : outer;
                std::vector<embedded_item> pending_items;
                schedule(pending_items, out.embedded, after_outer);
                while (!pending_items.empty()) {
                    embedded_item e = std::move(pending_items.back());
                    pending_items.pop_back();
                    if (!e.content) [[unlikely]]
                        return e.content.kind();
                    std::size_t const first = failed ? 0 : written;
                    if (decoded->block.items.size() - first < e.size) [[unlikely]]
                        decoded->block.grow(written, first + e.size);
                    auto [after_inner, inner] =
                        out.decode_item<Cycles>(first, e.first, std::move(e.content), e.depth, true);
                    failed = failed || !after_inner;
                    if (!failed) {
                        out.links.push_back({e.tagged, first});
                        written = inner;
                    }
                    schedule(pending_items, out.embedded, after_inner);
                }
                decoded->encoded_cbor_data_items = links_of(out.links);
                decoded->block.items.resize(written);
                return error{};
            });
        if (failure != error{}) [[unlikely]]
            return std::unexpected(failure);
        return decoded;
    }
};

}

template <bool Cycles>
std::expected<owning<item>, error> decode_tree(std::string_view const encoded)
{
    auto decoded = dom::decoder::decode<Cycles>(encoded);
    if (!decoded) [[unlikely]]
        return std::unexpected(decoded.error());
    return tree_owner::tree_owned(std::move(*decoded));
}

}

/**
 * @brief Gives the root of the item that a tag 24 (RFC 8949 3.4.5.1) holds in its byte string.
 *
 * `tagged` is the tag node in `tree`.
 * cbor::decode() decodes that content when it decodes the tree, so the call only looks it up.
 *
 * @code{.example}
 * bytes: d8 18 42 61 61
 * call: auto const tree = cbor::decode(bytes)
 * result: owning item of 24(h'6161')
 * call: auto const inner = cbor::encoded_cbor_data_item(*tree, **tree)
 * result: item of "a"
 * call: inner->get<std::string_view>()
 * result: "a"
 * @endcode
 *
 * @retval incorrect_type the content of the tag 24 is not a byte string
 * @snippet doc_reference_item.cpp encoded_cbor_data_item
 * @see cbor::decode()
 * @see cbor::item
 *
 * @ingroup decode
 */
inline result<item> encoded_cbor_data_item(owning<item> const &tree, item const tagged)
{
    constexpr char const *what = "cbor::encoded_cbor_data_item: the item is not a tag 24 of this decoded tree";
    detail::tree const &decoded = detail::tree_owner::tree_found(tree, what);
    std::size_t const at = detail::tree_owner::index_of(tagged);
    auto const found =
        std::ranges::lower_bound(decoded.encoded_cbor_data_items, at, {}, &detail::tree::link::tagged);
    detail::validity::throw_logic_error_if(detail::tree_owner::tree_of(tagged) != &decoded ||
                                               found == decoded.encoded_cbor_data_items.end() || found->tagged != at,
                                           what);
    if (found->embedded == detail::tree::no_item) [[unlikely]]
        return result<item>(std::unexpect, error::incorrect_type);
    return result<item>(std::in_place, detail::tree_owner::item_at(decoded, found->embedded));
}

/**
 * @brief Decodes the one top-level item in `encoded` into a tree of cbor::item.
 *
 * It checks every head.
 * It does not check that a text string is UTF-8.
 * The tree holds one copy of `encoded`, and each text and byte string points into it, so the tree stays valid after
 * `encoded` ends.
 * A bignum whose magnitude fits 64 bits becomes an integer node.
 * A tag 24 is a tag node, and cbor::encoded_cbor_data_item() gives its decoded content.
 * A tag 28 and a tag 29 of the value-sharing registration are tag nodes, as every tag that decode does not interpret;
 * cbor::decode_cycles() resolves them.
 * One leading tag 55799 is read as its content, so the root is that content.
 * A second tag 55799 and a tag 55799 inside an item stay tag nodes.
 *
 * @code{.example}
 * message: ["hi", 1]
 * call: auto const tree = cbor::decode(bytes)
 * result: owning item of ["hi", 1]
 * call: auto const elements = (*tree)->elements()
 * result: 2 elements: "hi", 1
 * call: elements->size()
 * result: 2
 * @endcode
 * @code{.example}
 * bytes: 01 02
 * call: cbor::decode(bytes)
 * result: owning item of 1
 * @endcode
 * @code{.example}
 * bytes: c1 00
 * call: cbor::decode(bytes)
 * result: owning item of 1(0)
 * @endcode
 *
 * @retval too_little_data the item is not complete, or a count is larger than the bytes that are left
 * @retval syntax_error a head is not well-formed, or a simple value below 32 stands in the two-byte form. A byte after
 * the item is not read, so the input can be a CBOR sequence (RFC 8742)
 * @retval indefinite_length a string, an array or a map has an indefinite length
 * @retval nesting_depth_exceeded the item holds more than 1024 open arrays, maps and tags at one point
 * @retval inadmissible_type_for_tag_content a typed array (RFC 8746) whose content is not a byte string of whole
 * elements. A tag 2 or 3 over another content is an `unsigned_bignum` or `negative_bignum` item over that content,
 * a tag 24 over another content is a `tag` item over that content, and decode checks the content of no other tag.
 * @snippet doc_reference_item.cpp decode
 * @see cbor::item
 * @see cbor::decode_cycles()
 * @see cbor::encode()
 *
 * @ingroup decode
 */
inline result<owning<item>> decode(std::string_view const encoded)
{
    return result<owning<item>>(
        detail::decode_tree<false>(detail::dom::decoder::self_described_cbor_content(encoded)));
}

/**
 * @brief Reads one data item from a range of bytes.
 * @ingroup decode
 */
template <borrowed_range_of_bytes Encoded>
    requires(!std::is_array_v<std::remove_cvref_t<Encoded>>)
result<owning<item>> decode(Encoded &&encoded)
{
    return decode(detail::chars_of(encoded));
}

/**
 * @brief Does not compile: a `char const *`, a `char *` and a `char` array give no length of the bytes of CBOR, which can hold a NUL.
 * @ingroup decode
 */
template <detail::c_string P>
result<owning<item>> decode(P &&) =
    CBOR_DELETE("cbor: a char pointer or a char array gives no length of the bytes of CBOR, "
                "which can hold a NUL; pass std::string_view(arr, N) or a std::span of the bytes");

/**
 * @brief Decodes the one top-level item in `encoded` as cbor::decode() does, and resolves its tags 28 and 29.
 *
 * Tags 28 and 29 of the value-sharing registration are resolved, with a table for this call: a tag 28 makes no
 * node and marks the node of its content, and a tag 29 with the index n is a `shared_reference` node whose target is
 * the node that the n-th tag 28 marks. A tag 29 closes a cycle: its target is a node whose decode has not ended,
 * the node above the tag 29 or that node itself. A tag 29 that names a node whose decode has ended is an error. The
 * content of a tag 24 has its own table. cbor::encode() and cbor::to_edn() write such a tree, with a tag 28 and a
 * tag 29 only for a cycle.
 *
 * @code{.example}
 * bytes: d8 1c 81 d8 1d 00
 * call: auto const tree = cbor::decode_cycles(bytes)
 * result: owning item of 28([29(0)])
 * call: auto const elements = (*tree)->elements()
 * result: 1 element: 28([29(0)])
 * call: elements->front().type()
 * result: cbor::type::shared_reference
 * @endcode
 *
 * @retval too_little_data, syntax_error, indefinite_length, nesting_depth_exceeded as cbor::decode()
 * @retval sharedref_index_not_marked a tag 29 whose index names no tag 28 before it
 * @retval sharedref_not_defined a tag 29 that names a tag 28 whose content is only tags 28 and this tag 29, as in
 * `28(29(0))`
 * @retval sharedref_not_cyclic a tag 29 that names a tag 28 whose content is decoded to its end, as in
 * `[28(1), 29(0)]`
 * @retval inadmissible_type_for_tag_content a tag 29 over an item that is not an unsigned integer, or a typed array
 * (RFC 8746) whose content is not a byte string of whole elements
 * @see cbor::decode()
 * @see cbor::to_edn(item)
 * @see cbor::encode()
 *
 * @ingroup decode
 */
inline result<owning<item>> decode_cycles(std::string_view const encoded)
{
    return result<owning<item>>(
        detail::decode_tree<true>(detail::dom::decoder::self_described_cbor_content(encoded)));
}

/**
 * @brief Reads one data item from a range of bytes, and resolves its tags 28 and 29.
 * @ingroup decode
 */
template <borrowed_range_of_bytes Encoded>
    requires(!std::is_array_v<std::remove_cvref_t<Encoded>>)
result<owning<item>> decode_cycles(Encoded &&encoded)
{
    return decode_cycles(detail::chars_of(encoded));
}

/**
 * @brief Does not compile: a `char const *`, a `char *` and a `char` array give no length of the bytes of CBOR, which can hold a NUL.
 * @ingroup decode
 */
template <detail::c_string P>
result<owning<item>> decode_cycles(P &&) =
    CBOR_DELETE("cbor: a char pointer or a char array gives no length of the bytes of CBOR, "
                "which can hold a NUL; pass std::string_view(arr, N) or a std::span of the bytes");

}
