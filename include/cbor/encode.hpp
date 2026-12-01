/**
 * @file
 * Writes a tree of cbor::item as CBOR into a span, a byte container or a writer, with cbor::encode, and into a list
 * of `struct iovec` pieces, with cbor::encode_iov.
 * https://www.rfc-editor.org/rfc/rfc8949#section-3
 * https://www.rfc-editor.org/rfc/rfc8746#section-2
 */
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <memory>
#include <limits>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#if __has_include(<sys/uio.h>)
#include <sys/uio.h>
#endif

#include "core.hpp"
#include "error.hpp"
#include "validity.hpp"
#include "head.hpp"
#include "item.hpp"
#include "ref.hpp"
#include "result.hpp"

namespace cbor
{

#if __has_include(<sys/uio.h>)
/**
 * @brief Writes the tree at `root` into a list of `struct iovec` pieces, not into one buffer.
 *
 * The result gives the pieces in order and holds their storage and the owners of the pieces that refer to strings.
 * The pieces are for sending only: `writev`, `sendmsg`, `IORING_OP_WRITEV` and `IORING_OP_SENDMSG`.
 * The program holds the `ref` until the call returns or until the last completion of the request.
 * The bytes are those of cbor::encode().
 * The function exists where `<sys/uio.h>` exists.
 * The errors are those of cbor::encode().
 * A piece that refers to the string of an owner points into memory that the owner holds as const; a call that writes
 * into the pieces, such as `readv`, is a wrong use.
 *
 * @see cbor::encode()
 * @see cbor::encode_iov(owning<item> const &)
 *
 * @ingroup decode
 */
result<ref<std::span<iovec const>>> encode_iov(item const root);

/**
 * @brief Writes the tree that `root` owns into a list of `struct iovec` pieces, and refers to its long strings.
 *
 * A byte or text string longer than `CBOR_ENCODER_COPYBREAK` bytes is a piece that points into the tree; a shorter
 * one is copied into a block. The result holds the whole tree alive. The bytes and the errors are those of
 * cbor::encode_iov(item).
 *
 * @code{.example}
 * message: [1, "a"]
 * call: auto const tree = cbor::decode(bytes)
 * result: owning item of [1, "a"]
 * call: cbor::encode_iov(*tree)
 * result: ref to 1 piece, the 4 bytes 82 01 61 61
 * @endcode
 *
 * @snippet doc_reference_item.cpp encode_iov
 * @see cbor::encode_iov(item)
 *
 * @ingroup decode
 */
result<ref<std::span<iovec const>>> encode_iov(owning<item> const &root);

#endif

namespace detail
{

class encoding
{
public:
    static constexpr std::size_t block_size = CBOR_ENCODER_BLOCK_SIZE;
    static constexpr std::size_t copybreak = CBOR_ENCODER_COPYBREAK;
    static_assert(block_size >= head::widest_size, "A block must hold one whole head or float.");
    static constexpr std::size_t inline_buffer_size = CBOR_ENCODER_INLINE_BUFFER_SIZE;
    static_assert(inline_buffer_size >= head::widest_size, "The inline buffer must hold one whole head or float.");

    template <class Target>
    static std::expected<std::size_t, error> encode_into(Target &&target, item const root);

    static std::expected<std::string, error> encode_to_string(item const root);

private:
    struct size_of_items;

    template <bool Wide>
    struct one_window;

    template <class Writer>
    struct through_block;

#if __has_include(<sys/uio.h>)
    class iov_writer;

    template <bool Refers>
    struct into_blocks;
#endif

    static bytes part_of_block(std::span<char const> block, std::size_t first, std::size_t size) noexcept;
    static head head_with(major_type major, std::uint8_t info, std::uint64_t argument) noexcept;
    static head head_of(item const node) noexcept;
    static head head_of(item const node, cbor::type t) noexcept;
    static std::optional<detail::heads::head> integer_of_bignum(item const node) noexcept;
    template <class F>
    static std::expected<void, error> for_each_child(item const node, F &&f);
    template <class Out>
    static std::expected<void, error> write_items(Out &out, item const root) noexcept(
        noexcept(out.head(head{})) && noexcept(out.string(root)));
    template <class Out>
    static std::expected<void, error> write_item(Out &out, item const node, head const &h);

    class depth_first_search;

    template <class Target, class Walk>
    static std::expected<std::size_t, error> write_into_target(Target &&target, Walk const &walk);

#if __has_include(<sys/uio.h>)
    template <bool Refers>
    static std::expected<ref<std::span<iovec const>>, error> encode_iov_of(iov_writer &writer, item const root);
    static std::expected<ref<std::span<iovec const>>, error> encode_iov_of(item const root);
    static std::expected<ref<std::span<iovec const>>, error> encode_iov_of(owning<item> const &root);
#endif

#if __has_include(<sys/uio.h>)
    friend result<ref<std::span<iovec const>>> cbor::encode_iov(item const root);
    friend result<ref<std::span<iovec const>>> cbor::encode_iov(owning<item> const &root);
#endif
};

}

/**
 * @brief Writes the tree at `root` and gives the count of bytes written.
 *
 * Each integer, length and tag number keeps the width of its head, from `additional_information()`.
 * A float keeps its width.
 * A tree without a `shared_reference` is written with no recursion, and the call writes no tag 28 or 29 of its own. A bignum whose magnitude fits 64 bits is written as the integer.
 * A tag 28 and a tag 29 of a tree of cbor::lazy::to_item() are written as they are.
 * A `shared_reference` stands for the item it names.
 * An item that a depth-first walk reaches again while it is inside that item gets a tag 28, and each edge that
 * reaches it again is a tag 29 with the index of that mark, in its shortest head.
 * `out` is one of these:
 * - a container of bytes, for example `std::string`: the call appends;
 * - a `std::span` of `char`, `unsigned char` or `std::byte`: the call writes into it and allocates nothing;
 * - an object with `allocate(std::size_t)`, which gives a writer with `append(std::string_view)` and
 *   `done(std::size_t)`.
 *
 * @code{.example}
 * message: [1, "a"]
 * call: auto const tree = cbor::decode(bytes)
 * result: owning item of [1, "a"]
 * call: std::string out;
 * result: ""
 * call: cbor::encode(out, **tree)
 * result: 4
 * call: out
 * result: 4 bytes: 82 01 61 61
 * call: bytes
 * result: 4 bytes: 82 01 61 61
 * @endcode
 *
 * @code{.example}
 * bytes: d8 1c 81 d8 1d 00
 * call: auto const tree = cbor::decode(bytes)
 * result: owning item of 28([29(0)])
 * call: std::string out;
 * result: ""
 * call: cbor::encode(out, **tree)
 * result: 6
 * call: out
 * result: 6 bytes: d8 1c 81 d8 1d 00
 * @endcode
 *
 * @retval no_buffer_space the span is too short
 * @retval nesting_depth_exceeded the tree holds a `shared_reference`, and the path through its references is deeper
 * than the stack of the thread holds
 * @retval value_too_large, not_enough_memory, io_error the error of a writer, from its `std::errc`
 * @snippet doc_reference_item.cpp encode
 * @see cbor::encode_iov()
 * @see cbor::decode()
 *
 * @ingroup encode
 */
template <class Target>
    requires detail::is_target_v<std::remove_reference_t<Target>>
result<std::size_t> encode(Target &&out, item const root);

/**
 * @brief Writes the tree at `root` into a new `std::string`: the bytes that cbor::encode(Target &&, item) appends.
 *
 * @retval nesting_depth_exceeded as cbor::encode(Target &&, item)
 * @throws std::bad_alloc a refused allocation of the result
 * @see cbor::encode(owning<item> const &)
 *
 * @ingroup encode
 */
result<std::string> encode(item const root);

/**
 * @brief Writes the tree that `tree` owns into a new `std::string`, as cbor::encode(item) writes its root.
 *
 * @retval nesting_depth_exceeded as cbor::encode(Target &&, item)
 * @throws std::bad_alloc a refused allocation of the result
 * @see cbor::encode(item)
 *
 * @ingroup encode
 */
result<std::string> encode(owning<item> const &tree);

struct detail::encoding::size_of_items {
    std::size_t bytes = 0;

    bool head(detail::head const h) noexcept
    {
        bytes = detail::saturating_add(bytes, h.size());
        return true;
    }

    bool string(item const node) noexcept
    {
        bytes = detail::saturating_add(bytes, node.length());
        return true;
    }

    error failure() const noexcept
    {
        return error::value_too_large;
    }
};

template <bool Wide>
struct detail::encoding::one_window {
    sink<Wide> rest;

    CBOR_ALWAYS_INLINE bool head(detail::head const h) noexcept
    {
        rest = write_head(std::move(rest), h);
        return static_cast<bool>(rest);
    }

    CBOR_ALWAYS_INLINE bool string(item const node) noexcept
    {
        rest = std::move(rest).put(node.bytes_of_string());
        return static_cast<bool>(rest);
    }

    error failure() const noexcept
    {
        return error::no_buffer_space;
    }
};

template <class Writer>
struct detail::encoding::through_block {
    Writer &writer;
    std::array<char, inline_buffer_size> block;
    std::size_t used = 0;
    std::size_t written = 0;
    std::errc refused{};

    explicit through_block(Writer &w) noexcept : writer(w)
    {
    }

    bool keep(std::expected<void, std::errc> const &appended)
    {
        if (appended) [[likely]]
            return true;
        refused = appended.error();
        return false;
    }

    bool flush()
    {
        std::size_t const size = std::exchange(used, 0);
        written += size;
        return keep(writer.append(part_of_block(block, 0, size).text()));
    }

    bool head(detail::head const h)
    {
        auto const write = [h](sink<true> s) noexcept { return write_head(std::move(s), h); };
        if (sink<true>::write_into(std::span(block), used, write)) [[likely]]
            return true;
        return flush() && sink<true>::write_into(std::span(block), used, write);
    }

    bool string(item const node)
    {
        detail::bytes const run = node.bytes_of_string();
        if (sink<true>::write_into(std::span(block), used,
                                   [run](sink<true> s) noexcept { return std::move(s).put(run); })) [[likely]]
            return true;
        if (!flush()) [[unlikely]]
            return false;
        written += run.size();
        return keep(writer.append(run.text()));
    }

    error failure() const noexcept
    {
        return detail::validity::writer_error(refused);
    }
};

#if __has_include(<sys/uio.h>)
class detail::encoding::iov_writer
{
    struct storage {
        std::vector<std::vector<char>> blocks;
        std::vector<std::shared_ptr<void const>> owners;
        std::vector<iovec> pieces;
    };

    std::shared_ptr<storage> kept = std::make_shared<storage>();

    std::span<char> preallocate(std::size_t const size)
    {
        kept->blocks.emplace_back(size);
        return std::span(kept->blocks.back());
    }

    void append_ref(detail::bytes const piece)
    {
        kept->pieces.push_back(piece.piece());
    }

    void postallocate(detail::bytes const part)
    {
        if (part.size() != 0)
            append_ref(part);
    }

    void push_owner(std::shared_ptr<void const> owner)
    {
        kept->owners.push_back(std::move(owner));
    }

    ref<std::span<iovec const>> release()
    {
        std::span<iovec const> const pieces = kept->pieces;
        return {std::move(kept), pieces};
    }

    friend class detail::encoding;
};

template <bool Refers>
struct detail::encoding::into_blocks {
    iov_writer &writer;
    std::span<char> block{};
    std::size_t used = 0;
    std::size_t closed = 0;

    void close()
    {
        writer.postallocate(part_of_block(block, closed, used - closed));
        closed = used;
    }

    void take_block(std::size_t const needed)
    {
        close();
        block = writer.preallocate(std::max(needed, block_size));
        used = 0;
        closed = 0;
    }

    bool head(detail::head const h)
    {
        auto const write = [h](sink<true> s) noexcept { return write_head(std::move(s), h); };
        if (sink<true>::write_into(block, used, write)) [[likely]]
            return true;
        take_block(head::widest_size);
        return sink<true>::write_into(block, used, write);
    }

    bool string(item const node)
    {
        detail::bytes const run = node.bytes_of_string();
        if constexpr (Refers) {
            if (run.size() > copybreak) {
                close();
                writer.append_ref(run);
                return true;
            }
        }
        auto const write = [run](sink<true> s) noexcept { return std::move(s).put(run); };
        if (sink<true>::write_into(block, used, write)) [[likely]]
            return true;
        take_block(run.size());
        return sink<true>::write_into(block, used, write);
    }

    error failure() const noexcept
    {
        return error::no_buffer_space;
    }
};
#endif

inline detail::bytes detail::encoding::part_of_block(std::span<char const> const block, std::size_t const first,
                                                    std::size_t const size) noexcept
{
    return detail::read_with_new_budget(std::string_view(block),
                                        [first, size](detail::cursor c, detail::budget &) noexcept {
                                            return std::move(c).skip(first).take(size).value;
                                        });
}

inline detail::head detail::encoding::head_with(major_type const major, std::uint8_t const info,
                                                std::uint64_t const argument) noexcept
{
    return {argument,
            static_cast<std::uint8_t>(std::to_underlying(major) << head::additional_information_bits | info)};
}

inline detail::head detail::encoding::head_of(item const node) noexcept
{
    return head_of(node, node.type());
}

inline detail::head detail::encoding::head_of(item const node, cbor::type const t) noexcept
{
    std::uint8_t const info = node.additional_information();
    switch (t) {
    case cbor::type::unsigned_integer:
        return head_with(major_type::unsigned_integer, info, node.argument());
    case cbor::type::negative_integer:
        return head_with(major_type::negative_integer, info, node.argument());
    case cbor::type::byte_string:
        return head_with(major_type::byte_string, info, node.length());
    case cbor::type::text_string:
        return head_with(major_type::text_string, info, node.length());
    case cbor::type::array:
        return head_with(major_type::array, info, node.length());
    case cbor::type::map:
        return head_with(major_type::map, info, node.length());
    case cbor::type::unsigned_bignum:
    case cbor::type::negative_bignum:
    case cbor::type::tag:
    case cbor::type::typed_array:
        return head_with(major_type::tag, info, node.node().m_value);
    case cbor::type::shared_reference:
        return head_with(major_type::tag,
                         detail::heads::preferred_argument_info(std::to_underlying(rfc8949::tag_number::sharedref)),
                         std::to_underlying(rfc8949::tag_number::sharedref));
    case cbor::type::false_value:
    case cbor::type::true_value:
    case cbor::type::null:
    case cbor::type::undefined:
        return head_with(major_type::simple, info, info);
    case cbor::type::simple_value:
        return head_with(major_type::simple, info, node.node().m_value);
    case cbor::type::half_float:
    case cbor::type::single_float:
    case cbor::type::double_float:
        return head_with(major_type::simple, info,
                         detail::ieee754::encode_float(static_cast<rfc8949::simple_information>(info),
                                                       std::bit_cast<double>(node.node().m_value)));
    }
    return head_with(major_type::simple, info, info);
}

template <class F>
std::expected<void, error> detail::encoding::for_each_child(item const node, F &&f)
{
    switch (node.type()) {
    case cbor::type::array: {
        auto const elements = *node.elements_or_error();
        for (item const child : elements)
            if (auto const r = f(child); !r) [[unlikely]]
                return r;
        return {};
    }
    case cbor::type::map: {
        auto const pairs = *node.pairs_or_error();
        for (auto const [key, value] : pairs) {
            if (auto const r = f(key); !r) [[unlikely]]
                return r;
            if (auto const r = f(value); !r) [[unlikely]]
                return r;
        }
        return {};
    }
    case cbor::type::tag:
    case cbor::type::unsigned_bignum:
    case cbor::type::negative_bignum:
    case cbor::type::typed_array:
        return f(node.content());
    default:
        return {};
    }
}

inline std::optional<detail::heads::head> detail::encoding::integer_of_bignum(item const node) noexcept
{
    cbor::type const t = node.type();
    if (t != cbor::type::unsigned_bignum && t != cbor::type::negative_bignum) [[likely]]
        return std::nullopt;
    item const content = node.content();
    if (content.type() != cbor::type::byte_string)
        return std::nullopt;
    return detail::heads::convert_bignum_to_integer(node.node().m_value, content.bytes());
}

template <class Out>
CBOR_ALWAYS_INLINE inline std::expected<void, error> detail::encoding::write_item(Out &out, item const node,
                                                                                 head const &h)
{
    if (!out.head(h)) [[unlikely]]
        return std::unexpected(out.failure());
    unsigned const major = h.major();
    if (major != std::to_underlying(major_type::byte_string) && major != std::to_underlying(major_type::text_string))
        return {};
    if (!out.string(node)) [[unlikely]]
        return std::unexpected(out.failure());
    return {};
}

template <class Out>
std::expected<void, error> detail::encoding::write_items(Out &out, item const root) noexcept(
    noexcept(out.head(head{})) && noexcept(out.string(root)))
{
    std::size_t const count = root.descendants().size();
    for (std::size_t at = 0; at != count;) {
        item const node = root.descendant(at);
        cbor::type const t = node.type();
        if (t == cbor::type::unsigned_bignum || t == cbor::type::negative_bignum) [[unlikely]]
            if (auto const integer = integer_of_bignum(node)) {
                if (!out.head(head_with(integer->major, integer->info, integer->argument))) [[unlikely]]
                    return std::unexpected(out.failure());
                at += node.descendants().size();
                continue;
            }
        if (auto const r = write_item(out, node, head_of(node, t)); !r) [[unlikely]]
            return r;
        ++at;
    }
    return {};
}

class detail::encoding::depth_first_search
{
    struct frame {
        std::size_t node;
        std::uint64_t index;
        frame const *up;
    };

    std::vector<std::size_t> targets;
    std::unordered_map<std::size_t, std::uint64_t> open;
    bool path_in_map = false;

    static item followed(item const child)
    {
        if (child.type() == cbor::type::shared_reference) [[unlikely]]
            return child.target();
        return child;
    }

    void enter_path(frame const &here)
    {
        for (frame const *f = &here; f != nullptr; f = f->up)
            open.emplace(f->node, f->index);
        path_in_map = true;
    }

    std::expected<void, error> find_back_edges(item const node, frame const *const up)
    {
        if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
            return r;
        frame const here{node.index, 0, up};
        if (path_in_map) [[unlikely]]
            open.emplace(node.index, 0);
        if (auto const r = for_each_child(node, [this, &here](item const child) { return follow_edge(child, here); });
            !r) [[unlikely]]
            return r;
        if (path_in_map) [[unlikely]]
            open.erase(node.index);
        return {};
    }

    std::expected<void, error> follow_edge(item const child, frame const &here)
    {
        bool const reference = child.type() == cbor::type::shared_reference;
        item const next = followed(child);
        if (reference && !path_in_map) [[unlikely]]
            enter_path(here);
        if (path_in_map && open.contains(next.index)) [[unlikely]] {
            targets.push_back(next.index);
            return {};
        }
        return find_back_edges(next, &here);
    }

    template <class Out>
    std::expected<std::uint64_t, error> write(Out &out, item const node, frame const *const up, std::uint64_t marks)
    {
        if (auto const r = detail::validity::check_recursion_limit(); !r) [[unlikely]]
            return std::unexpected(r.error());
        std::uint64_t const index = marks;
        if (!targets.empty() && std::ranges::binary_search(targets, node.index)) [[unlikely]] {
            if (!out.head(preferred_head_of_tag(rfc8949::tag_number::shareable))) [[unlikely]]
                return std::unexpected(out.failure());
            ++marks;
        }
        if (auto const integer = integer_of_bignum(node)) [[unlikely]] {
            if (!out.head(head_with(integer->major, integer->info, integer->argument))) [[unlikely]]
                return std::unexpected(out.failure());
            return marks;
        }
        if (auto const r = write_item(out, node, head_of(node)); !r) [[unlikely]]
            return std::unexpected(r.error());
        frame const here{node.index, index, up};
        if (path_in_map) [[unlikely]]
            open.emplace(node.index, index);
        if (auto const r = for_each_child(node,
                                          [this, &out, &here, &marks](item const child) -> std::expected<void, error> {
                                              auto const m = write_edge(out, child, here, marks);
                                              if (!m) [[unlikely]]
                                                  return std::unexpected(m.error());
                                              marks = *m;
                                              return {};
                                          });
            !r) [[unlikely]]
            return std::unexpected(r.error());
        if (path_in_map) [[unlikely]]
            open.erase(node.index);
        return marks;
    }

    template <class Out>
    std::expected<std::uint64_t, error> write_edge(Out &out, item const child, frame const &here,
                                                   std::uint64_t const marks)
    {
        bool const reference = child.type() == cbor::type::shared_reference;
        item const next = followed(child);
        if (reference && !path_in_map) [[unlikely]]
            enter_path(here);
        if (path_in_map) [[unlikely]] {
            if (auto const at = open.find(next.index); at != open.end()) {
                if (!out.head(preferred_head_of_tag(rfc8949::tag_number::sharedref)) ||
                    !out.head(head_with(major_type::unsigned_integer,
                                        detail::heads::preferred_argument_info(at->second), at->second))) [[unlikely]]
                    return std::unexpected(out.failure());
                return marks;
            }
        }
        return write(out, next, &here, marks);
    }

    static head preferred_head_of_tag(rfc8949::tag_number const number) noexcept
    {
        return head_with(major_type::tag, detail::heads::preferred_argument_info(std::to_underlying(number)),
                         std::to_underlying(number));
    }

public:
    std::expected<void, error> find_back_edges_from(item const root)
    {
        if (auto const r = find_back_edges(followed(root), nullptr); !r) [[unlikely]]
            return r;
        std::ranges::sort(targets);
        auto const repeated = std::ranges::unique(targets);
        targets.erase(repeated.begin(), repeated.end());
        return {};
    }

    template <class Out>
    std::expected<void, error> write_from(Out &out, item const root)
    {
        open.clear();
        path_in_map = false;
        if (auto const r = write(out, followed(root), nullptr, 0); !r) [[unlikely]]
            return std::unexpected(r.error());
        return {};
    }
};

template <class Target, class Walk>
std::expected<std::size_t, error> detail::encoding::write_into_target(Target &&target, Walk const &walk)
{
    using U = std::remove_cvref_t<Target>;
    if constexpr (requires { typename U::element_type; } && requires { std::span(target); } &&
                  !requires { target.resize(std::size_t{}); }) {
        std::size_t used = 0;
        std::expected<void, error> walked;
        bool const fits = sink<false>::write_into(std::span(target), used, [&walk, &walked](sink<false> s) {
            one_window<false> out{std::move(s)};
            walked = walk(out);
            return std::move(out.rest);
        });
        if (!walked) [[unlikely]]
            return std::unexpected(walked.error());
        if (!fits) [[unlikely]]
            return std::unexpected(error::no_buffer_space);
        return used;
    } else if constexpr (byte_container<U>) {
        size_of_items measured;
        if (auto const r = walk(measured); !r) [[unlikely]]
            return std::unexpected(r.error());
        std::expected<void, error> walked;
        bool const fits = sink<true>::append_to(
            target, measured.bytes,
            [&walk, &walked](sink<true> s) noexcept(noexcept(walk(std::declval<one_window<true> &>()))) {
                one_window<true> out{std::move(s)};
                walked = walk(out);
                return std::move(out.rest);
            });
        if (!walked) [[unlikely]]
            return std::unexpected(walked.error());
        if (!fits) [[unlikely]]
            return std::unexpected(error::no_buffer_space);
        return measured.bytes;
    } else {
        decltype(auto) writer = target.allocate(0);
        through_block<std::remove_reference_t<decltype(writer)>> out(writer);
        if (auto const r = walk(out); !r) [[unlikely]]
            return std::unexpected(r.error());
        if (!out.flush()) [[unlikely]]
            return std::unexpected(out.failure());
        if (auto const r = writer.done(out.written); !r) [[unlikely]]
            return std::unexpected(detail::validity::writer_error(r.error()));
        return out.written;
    }
}

template <class Target>
std::expected<std::size_t, error> detail::encoding::encode_into(Target &&target, item const root)
{
    if (root.holds_shared_reference()) [[unlikely]] {
        depth_first_search shared;
        if (auto const r = shared.find_back_edges_from(root); !r) [[unlikely]]
            return std::unexpected(r.error());
        return write_into_target(target, [&shared, root](auto &out) { return shared.write_from(out, root); });
    }
    return write_into_target(
        target, [root](auto &out) noexcept(noexcept(write_items(out, root))) { return write_items(out, root); });
}

template <class Target>
    requires detail::is_target_v<std::remove_reference_t<Target>>
result<std::size_t> encode(Target &&out, item const root)
{
    return result<std::size_t>(detail::encoding::encode_into(std::forward<Target>(out), root));
}

inline std::expected<std::string, error> detail::encoding::encode_to_string(item const root)
{
    std::string out;
    if (auto const r = encode_into(out, root); !r) [[unlikely]]
        return std::unexpected(r.error());
    return out;
}

inline result<std::string> encode(item const root)
{
    return result<std::string>(detail::encoding::encode_to_string(root));
}

inline result<std::string> encode(owning<item> const &tree)
{
    return result<std::string>(detail::encoding::encode_to_string(*tree));
}

#if __has_include(<sys/uio.h>)
template <bool Refers>
std::expected<ref<std::span<iovec const>>, error> detail::encoding::encode_iov_of(iov_writer &writer,
                                                                                  item const root)
{
    into_blocks<Refers> out{writer};
    if (root.holds_shared_reference()) [[unlikely]] {
        depth_first_search shared;
        if (auto const r = shared.find_back_edges_from(root); !r) [[unlikely]]
            return std::unexpected(r.error());
        if (auto const r = shared.write_from(out, root); !r) [[unlikely]]
            return std::unexpected(r.error());
    } else if (auto const r = write_items(out, root); !r) [[unlikely]] {
        return std::unexpected(r.error());
    }
    out.close();
    return writer.release();
}

inline std::expected<ref<std::span<iovec const>>, error> detail::encoding::encode_iov_of(item const root)
{
    iov_writer writer;
    return encode_iov_of<false>(writer, root);
}

inline std::expected<ref<std::span<iovec const>>, error> detail::encoding::encode_iov_of(owning<item> const &root)
{
    iov_writer writer;
    writer.push_owner(root.held);
    return encode_iov_of<true>(writer, *root.held);
}

inline result<ref<std::span<iovec const>>> encode_iov(item const root)
{
    return result<ref<std::span<iovec const>>>(detail::encoding::encode_iov_of(root));
}

inline result<ref<std::span<iovec const>>> encode_iov(owning<item> const &root)
{
    return result<ref<std::span<iovec const>>>(detail::encoding::encode_iov_of(root));
}

#endif
}
