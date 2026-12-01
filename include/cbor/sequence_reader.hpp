/**
 * @file
 * Reads a CBOR Sequence that arrives in pieces. next() gives each
 * complete data item as a cbor::lazy, or too_little_data while the
 * item is not complete. Keeps a piece that it takes by move or in a
 * std::shared_ptr without a copy. Copies an item that spans two pieces.
 * https://www.rfc-editor.org/rfc/rfc8742#section-2
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "core.hpp"
#include "error.hpp"
#include "head.hpp"
#include "lazy.hpp"
#include "ref.hpp"
#include "result.hpp"
#include "validity.hpp"

namespace cbor
{

/**
 * @brief Reads a CBOR sequence (RFC 8742) whose bytes arrive in pieces, for example from a socket.
 *
 * `feed` gives the reader the next piece.
 * `next` gives the next item as a cbor::lazy when all of its bytes are there, and `too_little_data` while it waits.
 * `empty` is true when the reader holds no byte that no item took.
 *
 * `feed(std::move(s))` takes a `std::string` by move.
 * `feed(shared_ptr)` holds the piece without a copy.
 * `feed(view)` and `feed(s)` copy the bytes.
 * An item that is whole in a piece that the reader holds is a view into that piece.
 * The reader copies an item that the end of a piece cuts, and only the bytes of that item.
 * Each item keeps its bytes alive after later feeds and after the reader is gone.
 *
 * A char array, such as a literal, does not compile, because it holds a NUL after its last byte.
 * A `std::shared_ptr` to bytes that are not const does not compile.
 * The reader cannot be copied.
 * After an error other than `too_little_data`, every call of `next` gives that error, and `feed` keeps no byte.
 *
 * @code{.example}
 * bytes: 82 01 02 03
 * call: cbor::sequence_reader r
 * result: sequence_reader that holds no unread byte
 * call: auto first = bytes.substr(0, 2)
 * result: 2 bytes: 82 01
 * call: r.feed(std::move(first))
 * result: void
 * call: r.empty()
 * result: false
 * call: auto second = bytes.substr(2)
 * result: 2 bytes: 02 03
 * call: r.feed(std::move(second))
 * result: void
 * call: auto const array = r.next()
 * result: lazy of [1, 2]
 * call: array->size()
 * result: 2
 * call: auto const number = r.next()
 * result: lazy of 3
 * call: number->get<std::int64_t>()
 * result: 3
 * call: r.empty()
 * result: true
 * @endcode
 *
 * @retval too_little_data the item is not complete yet; feed more bytes
 * @retval syntax_error the bytes are not a well-formed item
 * @retval indefinite_length a head uses indefinite length
 * @throws std::logic_error a null `std::shared_ptr`, or a call on a reader that was moved from
 *
 * @snippet doc_reference_tools.cpp sequence_reader
 * @see cbor::sequence
 * @see cbor::lazy
 *
 * @ingroup tools
 */
class sequence_reader
{
    enum class phase { head, argument, string_content, elements };

    struct held_piece {
        std::shared_ptr<void const> owner;
        std::string_view bytes;
    };

    std::shared_ptr<std::string> buffer = std::make_shared<std::string>();
    std::size_t item_begin = 0;
    std::vector<held_piece> pieces;
    std::size_t piece_first = 0;
    std::size_t piece_offset = 0;
    std::size_t scanned = 0;
    std::uint64_t phase_end = 0;
    phase state = phase::head;
    std::uint64_t pending = 1;
    error failure{};

    static constexpr std::size_t growth_factor = 2;

    void throw_logic_error_if_moved_from() const
    {
        detail::validity::throw_logic_error_if_null(buffer,
                                                    "cbor::sequence_reader: the reader was moved from");
    }

    detail::cursor scan_item(std::string_view const item, detail::budget &work) noexcept
    {
        for (;;) {
            if (state == phase::string_content) {
                if (phase_end > item.size()) [[unlikely]]
                    return detail::cursor::fail(error::too_little_data);
                scanned = static_cast<std::size_t>(phase_end);
                state = phase::head;
                if (pending == 0)
                    return detail::cursor::over(item, work).skip(scanned);
            }
            if (state == phase::elements) {
                if (pending > item.size() - scanned) [[unlikely]]
                    return detail::cursor::fail(error::too_little_data);
                state = phase::head;
            }
            if (state == phase::argument)
                if (phase_end > item.size()) [[unlikely]]
                    return detail::cursor::fail(error::too_little_data);
            detail::cursor c = detail::cursor::over(item, work).skip(scanned);
            detail::fixed<detail::head::initial_byte_size> first;
            bool const initial_byte_is_there = c.peek(first);
            auto [rest, h] = detail::read_head(std::move(c));
            if (!rest) [[unlikely]] {
                if (rest.kind() == error::too_little_data && initial_byte_is_there) {
                    detail::head const initial{0, std::to_integer<std::uint8_t>(first.byte<0>())};
                    state = phase::argument;
                    phase_end = scanned + detail::heads::initial_byte_size +
                                detail::heads::argument_size(static_cast<std::uint8_t>(initial.info()));
                }
                return std::move(rest);
            }
            auto const major = static_cast<major_type>(h.major());
            state = phase::head;
            scanned = item.size() - rest.left();
            --pending;
            std::uint64_t children = 0;
            switch (major) {
            case major_type::byte_string:
            case major_type::text_string:
                phase_end = detail::validity::checked_add(std::uint64_t{scanned}, h.argument)
                                .value_or(std::numeric_limits<std::uint64_t>::max());
                state = phase::string_content;
                continue;
            case major_type::array:
            case major_type::map:
            case major_type::tag:
                children = detail::validity::count_enclosed_data_items(major, h.argument);
                break;
            default:
                break;
            }
            if (children != 0) {
                pending = detail::validity::checked_add(pending, children)
                              .value_or(std::numeric_limits<std::uint64_t>::max());
                state = phase::elements;
                continue;
            }
            if (pending == 0)
                return std::move(rest);
            if (major == major_type::array || major == major_type::map)
                state = phase::elements;
        }
    }

    std::uint64_t bytes_missing(std::size_t const available) const
    {
        switch (state) {
        case phase::string_content:
        case phase::argument:
            return phase_end - available;
        case phase::elements:
            return pending - (available - scanned);
        default:
            return 1;
        }
    }

    void append_bytes(std::string_view const bytes)
    {
        if (buffer.use_count() == 1) {
            if (item_begin >= buffer->size() - item_begin) {
                buffer->erase(0, item_begin);
                item_begin = 0;
            }
        } else if (!detail::validity::bytes_fit(bytes.size(), buffer->capacity() - buffer->size())) {
            std::string_view const rest = lazy::substr(*buffer, item_begin, buffer->size() - item_begin);
            auto block = std::make_shared<std::string>();
            block->reserve(std::max(buffer->capacity(),
                                    detail::validity::checked_mul(rest.size() + bytes.size(), growth_factor)
                                        .value_or(std::numeric_limits<std::size_t>::max())));
            block->append(rest);
            buffer = std::move(block);
            item_begin = 0;
        }
        buffer->append(bytes);
    }

    void push_piece(held_piece p)
    {
        if (p.bytes.empty())
            return;
        if (piece_first >= pieces.size() - piece_first) {
            std::shift_left(pieces.begin(), pieces.end(), static_cast<std::ptrdiff_t>(piece_first));
            pieces.resize(pieces.size() - piece_first);
            piece_first = 0;
        }
        pieces.push_back(std::move(p));
    }

    void piece_drop()
    {
        pieces[piece_first] = held_piece{};
        ++piece_first;
        piece_offset = 0;
    }

    void bytes_feed(std::string_view const bytes)
    {
        throw_logic_error_if_moved_from();
        if (failure != error{}) [[unlikely]]
            return;
        if (piece_first == pieces.size()) {
            append_bytes(bytes);
            return;
        }
        auto copy = std::make_shared<std::string const>(bytes);
        std::string_view const held(*copy);
        push_piece(held_piece{std::move(copy), held});
    }

    void failure_keep(error const e)
    {
        failure = e;
        pieces.clear();
        piece_first = 0;
        piece_offset = 0;
        buffer->resize(item_begin);
    }

    void reset_item_state()
    {
        scanned = 0;
        pending = 1;
        state = phase::head;
    }

public:
    /** @brief Makes a reader that holds no byte. */
    sequence_reader() = default;

    sequence_reader(sequence_reader const &) = delete;

    sequence_reader &operator=(sequence_reader const &) = delete;

    /**
     * @brief Takes the bytes and the state of @p other.
     * @param other the reader that throws on its next call
     */
    sequence_reader(sequence_reader &&other) = default;

    /**
     * @brief Takes the bytes and the state of @p other.
     * @param other the reader that throws on its next call
     */
    sequence_reader &operator=(sequence_reader &&other) = default;

    /** @brief Copies the bytes of a view to the end of the sequence. */
    template <borrowed_range_of_bytes Piece>
        requires(!std::is_array_v<Piece>)
    void feed(Piece const piece)
    {
        bytes_feed(detail::chars_of(piece));
    }

    /** @brief Copies the bytes of a container to the end of the sequence. */
    template <owning_range_of_bytes Piece>
        requires(!std::is_array_v<Piece>)
    void feed(Piece const &piece)
    {
        bytes_feed(detail::chars_of(piece));
    }

    /** @brief Takes a container by move and holds it as the next bytes of the sequence. */
    template <owning_range_of_bytes Piece>
    void feed(Piece &&piece)
    {
        feed(std::make_shared<Piece const>(std::move(piece)));
    }

    /** @brief Holds the bytes of @p piece as the next bytes of the sequence, without a copy. */
    template <owning_range_of_bytes Piece>
    void feed(std::shared_ptr<Piece const> piece)
    {
        throw_logic_error_if_moved_from();
        detail::validity::throw_logic_error_if_null(piece, "cbor::sequence_reader::feed: the piece is null");
        if (failure != error{}) [[unlikely]]
            return;
        std::string_view const bytes = detail::chars_of(*piece);
        push_piece(held_piece{std::move(piece), bytes});
    }

    /**
     * @brief Tells if the reader holds no byte that no item took.
     * @return `true` when every byte that was fed is in an item that `next` gave
     */
    bool empty() const
    {
        throw_logic_error_if_moved_from();
        return buffer->size() == item_begin && piece_first == pieces.size();
    }

    /** @brief Gives the next item when all of its bytes are there. */
    result<lazy> next()
    {
        return result<lazy>(next_or_error());
    }

private:
    std::expected<lazy, error> next_or_error()
    {
        throw_logic_error_if_moved_from();
        if (failure != error{}) [[unlikely]]
            return std::unexpected(failure);
        for (;;) {
            bool const copied = buffer->size() != item_begin;
            std::string_view window;
            if (copied)
                window = lazy::substr(*buffer, item_begin, buffer->size() - item_begin);
            else if (piece_first != pieces.size())
                window = lazy::substr(pieces[piece_first].bytes, piece_offset,
                                      pieces[piece_first].bytes.size() - piece_offset);
            error const r = detail::read_with_new_budget(
                window, [this, window](detail::cursor, detail::budget &work) noexcept {
                    return scan_item(window, work).kind();
                });
            if (r == error{}) {
                std::string_view const item = lazy::substr(window, 0, scanned);
                std::shared_ptr<void const> owner = copied ? buffer : pieces[piece_first].owner;
                if (copied) {
                    item_begin += scanned;
                } else {
                    piece_offset += scanned;
                    if (piece_offset == pieces[piece_first].bytes.size())
                        piece_drop();
                }
                reset_item_state();
                return lazy::view_top_level_item(std::move(owner), item);
            }
            if (r != error::too_little_data) [[unlikely]] {
                failure_keep(r);
                return std::unexpected(r);
            }
            if (!copied) {
                if (pieces.size() - piece_first <= 1)
                    return std::unexpected(error::too_little_data);
                append_bytes(window);
                piece_drop();
                continue;
            }
            if (piece_first == pieces.size())
                return std::unexpected(error::too_little_data);
            std::string_view const source = lazy::substr(pieces[piece_first].bytes, piece_offset,
                                                         pieces[piece_first].bytes.size() - piece_offset);
            std::size_t const n = static_cast<std::size_t>(
                std::min<std::uint64_t>(bytes_missing(window.size()), source.size()));
            append_bytes(lazy::substr(source, 0, n));
            piece_offset += n;
            if (piece_offset == pieces[piece_first].bytes.size())
                piece_drop();
        }
    }
};

}
