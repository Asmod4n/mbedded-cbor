/**
 * @file
 * Reads a CBOR data item in place, in bytes with a shared owner.
 * Finds a value by key, by index or by path. Gives a number, a text
 * string, a byte string, an array or a map. Gives a string, an array
 * and a map as a view of these bytes. Reads one element of a typed
 * array. to_item copies the data item into a tree of cbor::item.
 * https://www.rfc-editor.org/rfc/rfc8949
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
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#ifdef __STDCPP_FLOAT128_T__
#include <stdfloat>
#endif

#include "core.hpp"
#include "decode.hpp"
#include "error.hpp"
#include "head.hpp"
#include "item.hpp"
#include "item_size.hpp"
#include "path.hpp"
#include "ref.hpp"
#include "result.hpp"
#include "rfc8746.hpp"
#include "validity.hpp"

namespace cbor
{

struct lazy_elements;

struct lazy_entries;

struct lazy;

template <std::size_t N>
class edn_literal;

/**
 * @brief The result of a path that can select many nodes: a wildcard, a descendant segment, a slice, a filter or
 * several selectors.
 *
 * Each node is a cbor::lazy and holds the owner of the bytes.
 * A nodelist holds the values, not their places in the item.
 * `lazy.at_path<Path, cbor::nodelist>()`, `compile<cbor::nodelist>` and cbor::at_path() with such a query give a
 * nodelist.
 * A path that selects nothing gives an empty nodelist and no error.
 * The errors of the walk apply (cbor::at_path()).
 * `nodelist_too_long`: one step selects more nodes than the top-level item has bytes, for example a step that
 * repeats one selector many times.
 *
 * @code{.example}
 * message: {"a": [1, 2, 3]}
 * call: auto const nodes = doc->at_path<"$.a[*]", cbor::nodelist>()
 * result: nodelist of 3 nodes: 1, 2, 3
 * call: nodes->size()
 * result: 3
 * call: (*nodes)[2].get<int>()
 * result: 3
 * call: auto const none = doc->at_path<"$.b", cbor::nodelist>()
 * result: nodelist of 0 nodes
 * call: none->empty()
 * result: true
 * @endcode
 *
 * @snippet doc_reference_path.cpp nodelist
 * @see cbor::path::compile()
 * @see cbor::lazy
 *
 * @ingroup path
 */
using nodelist = std::vector<lazy>;

template <class T>
concept path_result = scalar_result<T> || view_result<T> || std::is_same_v<T, lazy> || std::is_same_v<T, nodelist>;

template <class E>
inline constexpr bool is_path_query_v = false;

/**
 * @brief A position in one top-level item: the owner of the bytes, the bytes and an offset.
 *
 * It holds no decoded value.
 * Each member function reads the bytes at the offset when it is called.
 * cbor::lazy::view() and cbor::lazy::adopt() make a lazy; a program cannot set its position.
 * A copy of a lazy is a second position in the same bytes.
 * Several threads read one lazy at the same time.
 * A `nodelist` is the result of a path that selects many nodes.
 * A lazy made with `cbor::lazy{}` holds no top-level item; each member function then throws `std::logic_error`.
 *
 * @code{.example}
 * message: [1, 2]
 * call: cbor::lazy const copy = *doc
 * result: lazy of [1, 2]
 * call: auto const second = copy.at(1)
 * result: lazy of 2
 * call: second->get<int>()
 * result: 2
 * @endcode
 *
 * @throws std::logic_error a member function of a lazy that holds no top-level item
 * @snippet doc_reference_lazy.cpp lazy
 * @see cbor::lazy::view()
 * @see cbor::lazy::adopt()
 *
 * @ingroup lazy
 */
struct lazy {
private:
    struct top_level_item {
        std::shared_ptr<void const> owner;
        std::string_view encoded;
    };

    top_level_item top_level;
    std::size_t offset{};
    std::uint64_t typed_array_tag{};

    static constexpr std::string_view no_bytes = std::string_view_literals::operator""sv("", 0);

    lazy(top_level_item t, std::size_t const o, std::uint64_t const tag = {})
        : top_level(std::move(t)), offset(o), typed_array_tag(tag)
    {
        if (top_level.encoded.data() == nullptr) [[unlikely]]
            top_level.encoded = no_bytes;
    }

public:
    lazy() = default;

    /**
     * @brief Gives the bytes from the position of the lazy to the end of its top-level bytes.
     *
     * For a lazy of a top-level item, these are the bytes of the item.
     * The bytes stay alive as long as the lazy lives.
     * A lazy that holds no top-level item gives an empty view.
     */
    std::string_view encoded() const;

    /**
     * @brief Makes the lazy of the top-level item in the bytes, in place.
     *
     * Nothing is copied.
     * The first form reads `encoded`, and `owner` keeps those bytes alive.
     * The second form reads `*owner`.
     * Every lazy, view and `ref` that comes from the result holds `owner`.
     * The call does not check that the bytes are one complete item.
     * A step on the lazy finds a missing part.
     * No step reads bytes after the item.
     * The call reads only the first head, to skip one tag 55799.
     *
     * @code{.example}
     * message: {"id": 42}
     * call: auto const owner = std::make_shared<std::string const>(bytes)
     * result: shared_ptr to 6 bytes: a1 62 69 64 18 2a
     * call: auto const doc2 = cbor::lazy::view(owner)
     * result: lazy of {"id": 42}
     * call: auto const id = doc2->at("id")
     * result: lazy of 42
     * call: id->get<std::int64_t>()
     * result: 42
     * @endcode
     *
     * @throws std::logic_error an empty `owner` in the first form
     * @snippet doc_reference_lazy.cpp view
     * @see cbor::lazy::adopt()
     * @see cbor::lazy::at()
     */
    template <borrowed_range_of_bytes Encoded>
    static result<lazy> view(std::shared_ptr<void const> owner, Encoded const &encoded);
    /**
     * @brief Makes the lazy of the top-level item in `*owner`, in place.
     * @throws std::logic_error a null `owner`
     */
    template <owning_range_of_bytes Encoded>
    static result<lazy> view(std::shared_ptr<Encoded const> owner);
    /**
     * @brief Does not compile: the owner of the bytes is a `std::shared_ptr<T const>`, because a change of a `T` that
     * is not const can free the bytes that a lazy reads.
     */
    template <owning_range_of_bytes Encoded>
    static result<lazy> view(std::shared_ptr<Encoded> owner) =
        CBOR_DELETE("cbor::lazy::view takes a std::shared_ptr<T const>: a change of a T that is not const can free "
                    "the bytes that the lazy reads");
    /**
     * @brief Makes the lazy of the top-level item in @p encoded, and moves the bytes into a new owner.
     *
     * Nothing is copied.
     * Every lazy, view and `ref` that comes from the result holds that owner, so the bytes stay alive as long as one
     * of them lives.
     * `Encoded` is a container of `char` that owns its bytes, for example `std::string`.
     * An lvalue, a `std::string_view` and a literal do not compile.
     * The call reads only the first head, to skip one tag 55799.
     * A step on the lazy reports broken input.
     *
     * @code{.example}
     * message: {"id": 42}
     * call: auto const doc2 = cbor::lazy::adopt(std::move(bytes))
     * result: lazy of {"id": 42}
     * call: auto const id = doc2->at("id")
     * result: lazy of 42
     * call: id->get<std::int64_t>()
     * result: 42
     * @endcode
     *
     * @throws std::bad_alloc an allocation of the owner fails
     * @snippet doc_reference_lazy.cpp adopt
     * @see cbor::lazy::view()
     * @see cbor::lazy::at()
     */
    template <owning_range_of_bytes Encoded>
    static result<lazy> adopt(Encoded &&encoded);
    /**
     * @brief Does not compile: cbor::lazy::adopt() moves the bytes into a new owner, so it takes an rvalue.
     */
    template <detail::lvalue_owning_range_of_bytes Encoded>
    static result<lazy> adopt(Encoded &&) =
        CBOR_DELETE("cbor::lazy::adopt moves the bytes into a new owner: pass std::move(encoded), or pass a "
                    "std::shared_ptr<T const> to cbor::lazy::view");

    /**
     * @brief Gives the lazy of the value of a text key of a map.
     *
     * `at(key)` with a text gives the value of the first pair of a map whose key is the text `key`.
     * cbor::lazy::at() with an integer reads an integer key or an element.
     * A text key does not match a byte string with the same bytes.
     * The call passes a tag that it does not interpret, and reads into a tag 24.
     * It reads no value; cbor::lazy::get() does.
     *
     * @code{.example}
     * bytes: a2 64 63 61 72 73 82 a1 62 68 70 05 a1 62 68 70 07 07 65 73 65 76 65 6e
     * call: auto const cars = doc->at("cars")
     * result: lazy of [{"hp": 5}, {"hp": 7}]
     * call: cars->size()
     * result: 2
     * call: auto const car = cars->at(1)
     * result: lazy of {"hp": 7}
     * call: auto const hp = car->at("hp")
     * result: lazy of 7
     * call: hp->get<int>()
     * result: 7
     * call: auto const seven = doc->at(7)
     * result: lazy of "seven"
     * call: seven->get<std::string_view>()
     * result: ref to "seven"
     * call: auto const first = cars->at(0)
     * result: lazy of {"hp": 5}
     * call: auto const first_hp = first->at("hp")
     * result: lazy of 5
     * call: first_hp->get<int>()
     * result: 5
     * @endcode
     *
     * @retval key_not_found no pair has the key
     * @retval not_indexable the lazy is not a map
     * @retval too_little_data, syntax_error, indefinite_length the bytes up to the value are broken
     * @snippet doc_reference_lazy.cpp at_text_key
     * @see cbor::lazy::at_path()
     * @see cbor::lazy::get()
     * @see cbor::lazy::entries()
     */
    result<lazy> at(std::string_view key) const;

    /**
     * @brief Gives the lazy of the value of an integer key of a map, or of one element of an array.
     *
     * On a map, `at(n)` gives the value of the first pair whose key is the integer `n` (RFC 8949 3.1, major type 0 or
     * 1); a bignum key that holds `n` matches too.
     * On an array or a typed array, `at(i)` gives the element `i`, counted from 0.
     * Every integer type passes, also cbor::int128 and cbor::uint128, so the call reaches every key from -2^64 to
     * 2^64-1. `bool` and the character types do not compile.
     * The call passes a tag that it does not interpret, and reads into a tag 24.
     * It reads no value; cbor::lazy::get() does.
     *
     * @code{.example}
     * message: {"key": [1, 2, 3], 7: "seven"}
     * call: auto const seven = doc->at(7)
     * result: lazy of "seven"
     * call: seven->get<std::string_view>()
     * result: ref to "seven"
     * call: auto const list = doc->at("key")
     * result: lazy of [1, 2, 3]
     * call: auto const second = list->at(1)
     * result: lazy of 2
     * call: second->get<int>()
     * result: 2
     * call: list->at(-1)
     * result: unexpected cbor::error::index_out_of_bounds
     * @endcode
     *
     * @retval key_not_found no pair of the map has the key, or `n` is outside -2^64 to 2^64-1
     * @retval index_out_of_bounds `i` is negative or not less than the count
     * @retval not_indexable the lazy is not a map, an array or a typed array
     * @retval too_little_data, syntax_error, indefinite_length the bytes up to the child are broken
     * @snippet doc_reference_lazy.cpp at
     * @see cbor::lazy::at_path()
     * @see cbor::lazy::get()
     */
    template <class Integer>
        requires(detail::integer<Integer> && !std::same_as<Integer, bool> && !std::same_as<Integer, char> &&
                 !std::same_as<Integer, wchar_t> && !std::same_as<Integer, char8_t> &&
                 !std::same_as<Integer, char16_t> && !std::same_as<Integer, char32_t>)
    result<lazy> at(Integer key_or_index) const;

    /**
     * @brief Gives the lazy of the value of a key of any kind, written as an EDN literal `"..."_edn`.
     *
     * An integer literal is an integer key on a map and an index on an array, as cbor::lazy::at() with an integer.
     * A text literal is a text key, as cbor::lazy::at() with a text.
     * Every other literal gives the value of the first pair whose key is equivalent (RFC 8949 5.6.1), as the same
     * literal in a path does: a byte string, a float, an array, a map, a tag, a bignum or a simple value. A leading
     * tag 55799 is read through on both sides.
     * A text known only at run time takes cbor::path::compile() with `"$[" + text + "]"` and cbor::lazy::at_path().
     * The brackets hold an RFC 9535 selector first, so that form agrees with at only for a literal that is not an
     * integer and not a selector: `$[-1]` counts from the end, and `$[1:2]` is a slice.
     *
     * @code{.example}
     * message: {h'01': "bytes", [1, 2]: "pair", 1.5: "float"}
     * call: auto const found = doc->at("h'01'"_edn)
     * result: lazy of "bytes"
     * call: found->get<std::string_view>()
     * result: ref to "bytes"
     * call: auto const pair = doc->at("[1, 2]"_edn)
     * result: lazy of "pair"
     * call: pair->get<std::string_view>()
     * result: ref to "pair"
     * call: auto const real = doc->at("55799(1.5)"_edn)
     * result: lazy of "float"
     * call: real->get<std::string_view>()
     * result: ref to "float"
     * @endcode
     *
     * @retval key_not_found no pair of the map has the key
     * @retval index_out_of_bounds an integer literal is negative or not less than the count of an array
     * @retval not_indexable the lazy is not a map, or the literal is not an integer and the lazy is not a map
     * @retval too_little_data, syntax_error, indefinite_length the bytes up to the value are broken
     * @snippet doc_reference_lazy.cpp at_edn
     * @see cbor::literals::operator""_edn()
     * @see cbor::lazy::at_path()
     */
    template <std::size_t N>
    result<lazy> at(edn_literal<N> const &key) const;


    /**
     * @brief Reads the JSONPath (RFC 9535) `Path` from this lazy as the root `$`.
     *
     * Without `T` it gives the lazy of the node.
     * With a scalar `T` it reads the value as cbor::lazy::get() does.
     * A text, a byte string and a typed array come back as a `ref` that holds the owner.
     * `nodelist` gives every selected node.
     * The form with `e` gives the result type of the query; `e` comes from `cbor::path::compile<T>(%path)`, which
     * parses the path at run time.
     * A path that is not valid does not compile.
     * A path that can select more than one node does not compile, except with `nodelist`.
     *
     * @code{.example}
     * message: {"user": {"id": 42, "tags": ["a", "b"]}}
     * call: doc->at_path<"$.user.id", std::int64_t>()
     * result: 42
     * call: doc->at_path<"$.user.tags[-1]", std::string_view>()
     * result: ref to "b"
     * call: doc->at_path<"$.user.tags[*]", cbor::nodelist>()
     * result: nodelist of 2 nodes: "a", "b"
     * call: doc->at_path<"$.user">()
     * result: lazy of {"id": 42, "tags": ["a", "b"]}
     * @endcode
     *
     * @retval key_not_found, index_out_of_bounds, not_indexable a step finds no node
     * @retval incorrect_type, number_out_of_range the node does not read as `T`
     * @retval nesting_depth_exceeded a descendant segment goes deeper than the stack of the thread holds
     * @throws std::logic_error a query that is empty or moved from
     * @snippet doc_reference_lazy.cpp at_path
     * @see cbor::lazy::at()
     * @see cbor::lazy::get()
     */
    template <fixed_string Path>
        requires is_valid_path_v<Path>
    result<lazy> at_path() const;

    template <fixed_string Path, class T>
        requires(is_singular_query_v<Path> && scalar_result<T>)
    result<T> at_path() const;

    template <fixed_string Path, class T>
        requires(is_singular_query_v<Path> && view_result<T>)
    result<ref<T>> at_path() const;

    template <fixed_string Path, std::same_as<nodelist> T>
        requires is_valid_path_v<Path>
    result<nodelist> at_path() const;

    template <class E>
        requires is_path_query_v<E>
    result<typename E::result_type> at_path(E const &e) const;

    /**
     * @brief Gives the count of the head of an array or a map, or the count of the elements of a typed array.
     *
     * The count of an array or a map is the argument of its head (RFC 8949 section 3).
     * The count of a typed array is the count of whole elements in its bytes (RFC 8746 section 2).
     * It reads only the head.
     * It does not read the children.
     *
     * @code{.example}
     * message: {"a": 1, "b": 2}
     * call: doc->size()
     * result: 2
     * call: doc->empty()
     * result: false
     * @endcode
     *
     * @retval not_indexable the value is not an array, a map or a typed array
     * @retval too_little_data the count is larger than the bytes that are left
     * @snippet doc_reference_lazy.cpp size
     * @see cbor::lazy::empty()
     * @see cbor::lazy::elements()
     * @see cbor::lazy::entries()
     */
    result<std::uint64_t> size() const;

    /**
     * @brief Gives `true` when cbor::lazy::size() gives 0, and `false` when it gives another count.
     *
     * The errors of cbor::lazy::size() apply.
     *
     * @code{.example}
     * message: {"a": [], "b": [1]}
     * call: auto const a = doc->at("a")
     * result: lazy of []
     * call: a->empty()
     * result: true
     * call: auto const b = doc->at("b")
     * result: lazy of [1]
     * call: b->empty()
     * result: false
     * @endcode
     *
     * @snippet doc_reference_lazy.cpp empty
     * @see cbor::lazy::size()
     */
    result<bool> empty() const;

    /**
     * @brief Gives the kind of the value at the lazy.
     *
     * A tag 2 or 3 whose magnitude fits 64 bits gives `unsigned_integer` or `negative_integer`.
     * A larger bignum gives `unsigned_bignum` or `negative_bignum`.
     * A typed array (RFC 8746) gives `typed_array`.
     * Every other tag gives `tag`; the call does not pass it.
     *
     * @code{.example}
     * bytes: 84 01 61 61 c2 41 05 c1 00
     * call: auto const one = doc->at(0)
     * result: lazy of 1
     * call: one->type()
     * result: cbor::type::unsigned_integer
     * call: auto const text = doc->at(1)
     * result: lazy of "a"
     * call: text->type()
     * result: cbor::type::text_string
     * call: auto const big = doc->at(2)
     * result: lazy of 2(h'05')
     * call: big->type()
     * result: cbor::type::unsigned_integer
     * call: auto const tagged = doc->at(3)
     * result: lazy of 1(0)
     * call: tagged->type()
     * result: cbor::type::tag
     * @endcode
     *
     * @retval too_little_data, syntax_error the head is broken
     * @snippet doc_reference_lazy.cpp type
     * @see cbor::lazy::get()
     * @see cbor::lazy::to_item()
     */
    result<cbor::type> type() const;

    /**
     * @brief Reads the value at the lazy as `T`.
     *
     * | T | Reads |
     * |---|---|
     * | an integer type | an integer or a bignum that fits `T` |
     * | `double` | a float, or an integer or a bignum that a `double` holds exactly |
     * | `float` | a float, an integer or a bignum that a `float` holds exactly |
     * | `bool`, `std::nullptr_t` | `false` or `true`, `null` |
     * | `cbor::simple_value` | a simple value |
     * | `std::string_view`, `std::span<std::byte const>` | a text, a byte string, as a `ref` |
     * | `std::string` | a text, as a copy |
     * | `cbor::typed_array` | a typed array (RFC 8746), as a `ref` |
     * | `std::float128_t` | an element of a typed array of 128-bit floats |
     *
     * A `ref` views the bytes and holds their owner.
     * Only a `std::string` copies the bytes of the text.
     * The call passes a tag that it does not interpret.
     *
     * @code{.example}
     * message: {"name": "ann", "age": 300}
     * call: auto const at_name = doc->at("name")
     * result: lazy of "ann"
     * call: auto const name = at_name->get<std::string_view>()
     * result: ref to "ann"
     * call: **name
     * result: "ann"
     * call: auto const age = doc->at("age")
     * result: lazy of 300
     * call: age->get<std::int64_t>()
     * result: 300
     * call: age->get<std::uint16_t>()
     * result: 300
     * call: at_name->type()
     * result: cbor::type::text_string
     * @endcode
     *
     * @retval incorrect_type the value is of another kind
     * @retval number_out_of_range the number does not fit `T`, or a `float` does not hold the value exactly
     * @retval too_little_data a string is longer than the bytes that are left
     * @throws std::bad_alloc an allocation of a `std::string` fails
     * @snippet doc_reference_lazy.cpp get
     * @see cbor::lazy::at()
     * @see cbor::lazy::type()
     * @see cbor::lazy::to_item()
     */
    template <class T>
        requires scalar_result<T> || view_result<T> || std::same_as<T, float> || std::same_as<T, std::string>
    result<std::conditional_t<view_result<T>, ref<T>, T>> get() const;

    /**
     * @brief Gives the elements of an array, or of a typed array, as a view.
     *
     * Each element of the view is a `cbor::result<lazy>`.
     * The call reads only the head.
     * The view reads one element at each step.
     * The end of the view is `std::default_sentinel_t`, a sentinel, so the view is not a common range.
     * `std::views::common` gives a common range of it.
     *
     * @code{.example}
     * message: [1, 2, 3]
     * call: auto const elements = doc->elements()
     * result: lazy_elements of 3 elements: 1, 2, 3
     * call: elements->size()
     * result: 3
     * @endcode
     *
     * @retval not_indexable the value is not an array or a typed array
     * @retval indefinite_length the array has an indefinite length
     * @retval too_little_data the count is larger than the bytes that are left
     * @snippet doc_reference_lazy.cpp elements
     * @see cbor::lazy_elements
     * @see cbor::lazy::entries()
     * @see cbor::lazy::size()
     */
    result<lazy_elements> elements() const;

    /**
     * @brief Gives the pairs of a map, in the order of the bytes, as a view.
     *
     * Each element of the view is a `cbor::result<std::pair<lazy, lazy>>`: the key in `first`, the value in `second`.
     * A key that occurs twice occurs twice in the view.
     * The end of the view is `std::default_sentinel_t`, a sentinel, so the view is not a common range.
     * `std::views::common` gives a common range of it.
     *
     * @code{.example}
     * message: {"a": 1, "b": 2}
     * call: doc->entries()
     * result: lazy_entries of 2 pairs: "a": 1, "b": 2
     * @endcode
     *
     * @retval not_indexable the value is not a map
     * @retval indefinite_length the map has an indefinite length
     * @retval too_little_data the count is larger than the bytes that are left
     * @snippet doc_reference_lazy.cpp entries
     * @see cbor::lazy_entries
     * @see cbor::lazy::elements()
     * @see cbor::lazy::at()
     */
    result<lazy_entries> entries() const;

    /**
     * @brief Decodes the whole item at the lazy into a tree of cbor::item, as cbor::decode() does, except that tags 28
     * and 29 stay tag nodes, and that a tag 55799 inside the top-level item stays a tag node.
     *
     * The tree holds a copy of each text and byte string.
     * It does not view the bytes of the lazy, and stays valid after the lazy and its owner end.
     * The errors of cbor::decode() apply.
     *
     * @code{.example}
     * message: {"a": [1, "x"]}
     * call: auto const a = doc->at("a")
     * result: lazy of [1, "x"]
     * call: auto const tree = a->to_item()
     * result: owning item of [1, "x"]
     * call: (*tree)->type()
     * result: cbor::type::array
     * @endcode
     *
     * @retval too_little_data, syntax_error, indefinite_length, nesting_depth_exceeded a broken item, as
     * cbor::decode() gives
     * @snippet doc_reference_lazy.cpp to_item
     * @see cbor::item
     * @see cbor::decode()
     * @see cbor::lazy::get()
     */
    result<owning<item>> to_item() const;

private:
    struct resolved {
        top_level_item source;
        detail::heads::head h;
        std::size_t content_at;
        detail::validity::offset item_at;
    };

    struct typed_array_bytes {
        std::size_t offset;
        detail::bytes bytes;
    };

    template <class T>
    static std::expected<T, error> finish(detail::taken<T> read);

    template <borrowed_range_of_bytes Encoded>
    static lazy view_top_level_item(std::shared_ptr<void const> owner, Encoded const &encoded);

    template <owning_range_of_bytes Encoded>
    static lazy view_top_level_item(std::shared_ptr<Encoded const> owner);

    std::expected<owning<item>, error> to_item_or_error() const;

    std::expected<lazy, error> at_or_error(std::string_view key) const;

    template <class Integer>
        requires(detail::integer<Integer> && !std::same_as<Integer, bool> && !std::same_as<Integer, char> &&
                 !std::same_as<Integer, wchar_t> && !std::same_as<Integer, char8_t> &&
                 !std::same_as<Integer, char16_t> && !std::same_as<Integer, char32_t>)
    std::expected<lazy, error> at_or_error(Integer key_or_index) const;

    template <std::size_t N>
    std::expected<lazy, error> at_or_error(edn_literal<N> const &key) const;

    std::expected<std::uint64_t, error> size_or_error() const;

    std::expected<cbor::type, error> type_or_error() const;

    std::expected<lazy_elements, error> elements_or_error() const;

    std::expected<lazy_entries, error> entries_or_error() const;

    template <class T>
        requires scalar_result<T> || view_result<T> || std::same_as<T, float> || std::same_as<T, std::string>
    std::expected<std::conditional_t<view_result<T>, ref<T>, T>, error> get_or_error() const;

    std::expected<resolved, error> resolve_or_error() const;

    void throw_logic_error_if_no_top_level(char const *message) const;

    static detail::cursor read_from(std::string_view encoded, std::size_t offset,
                                    detail::budget &work) noexcept;

    static std::string_view substr(std::string_view bytes, std::size_t at, std::size_t size) noexcept;

    static detail::taken<detail::heads::head> read_head_within_limits(detail::cursor c) noexcept;

    static std::size_t pass_self_described_cbor_tags(std::string_view encoded, std::size_t at,
                                                     detail::budget &work) noexcept;

    static detail::taken<resolved> resolve_container(top_level_item source, std::size_t offset,
                                                     detail::budget &work);

    static detail::taken<resolved> resolve_tag_content(top_level_item source, std::size_t offset,
                                                       detail::budget &work);

    static detail::taken<resolved> resolve(lazy const &node, detail::budget &work);

    static detail::heads::head head_of_typed_array_element(std::uint64_t tag, detail::bytes element) noexcept;

    static detail::taken<typed_array_bytes> read_typed_array_bytes(resolved const &found,
                                                                   detail::budget &work);

    static detail::taken<detail::bytes> read_byte_string_of_tag(std::uint64_t tag,
                                                                detail::cursor content) noexcept;

    static std::optional<detail::heads::head> convert_bignum_to_integer(std::uint64_t tag,
                                                                        detail::bytes magnitude) noexcept;

    static detail::taken<bool> integer_key_equivalent(detail::cursor content, detail::heads::head const &k,
                                                      detail::heads::head const &key) noexcept;

    template <class T>
    static detail::taken<T> read_scalar(detail::heads::head h, detail::cursor content) noexcept;

    template <class T>
    static detail::taken<T> read_value(lazy const &node, detail::budget &work);

    template <std::integral Index>
    static detail::taken<lazy> select_index(resolved const &found, Index i, detail::budget &work);

    static detail::taken<lazy> select_integer_key_or_index(lazy const &node, detail::heads::head const &key,
                                                           bool argument_fits, detail::budget &work);

    template <class Key>
        requires std::same_as<Key, std::string_view> || std::same_as<Key, detail::heads::head>
    static detail::taken<lazy> find_key(resolved const &found, Key key, detail::budget &work);

    struct children {
        top_level_item source;
        std::size_t offset;
        std::uint64_t count;
        std::uint64_t typed_array_tag;
    };

    static detail::taken<children> read_elements(lazy const &node, detail::budget &work);

    static detail::taken<children> read_entries(lazy const &node, detail::budget &work);

    friend struct lazy_elements;

    friend struct lazy_entries;

    friend class path;

    friend class sequence_reader;

    friend class detail::canonical_ids;
};


/**
 * @brief The elements of one array, from cbor::lazy::elements().
 *
 * It is a forward range, a sized range and a borrowed range.
 * `*it` gives the lazy of the element, or the error of the element.
 * An iterator holds the owner of the bytes, so it stays valid after the lazy and the view end.
 * `front()` does not compile.
 * When the iterator cannot step over an element, `*it` gives `too_little_data` or another error of the bytes, and
 * each later position gives that error.
 * The view gives at most `size()` values.
 *
 * @code{.example}
 * message: [{"age": 31}, {"age": 20}, {"age": 40}]
 * call: auto const view = doc->elements()
 * result: lazy_elements of 3 elements: {"age": 31}, {"age": 20}, {"age": 40}
 * call: view->size()
 * result: 3
 * @endcode
 *
 * @snippet doc_reference_lazy.cpp lazy_elements
 * @see cbor::lazy::elements()
 * @see cbor::lazy_entries
 *
 * @ingroup lazy
 */
struct lazy_elements : std::ranges::view_interface<lazy_elements> {
    struct iterator {
        using iterator_concept = std::forward_iterator_tag;
        using value_type = result<lazy>;
        using difference_type = std::ptrdiff_t;

        iterator() = default;

        value_type operator*() const;

        iterator &operator++();

        iterator operator++(int)
        {
            iterator const before = *this;
            ++*this;
            return before;
        }

        bool operator==(iterator const &) const;

        bool operator==(std::default_sentinel_t) const
        {
            return left == 0;
        }

    private:
        iterator(lazy::top_level_item t, detail::validity::offset const o, std::uint64_t const l,
                 std::uint64_t const tag)
            : top_level(std::move(t)), offset(o), left(l), typed_array_tag(tag)
        {
        }

        lazy::top_level_item top_level;
        detail::validity::offset offset{};
        std::uint64_t left{};
        error failure{};
        std::uint64_t typed_array_tag{};

        std::expected<lazy, error> element_or_error() const;

        friend struct lazy_elements;

        friend class path;
    };

    iterator begin() const
    {
        return iterator{top_level, offset, count, typed_array_tag};
    }

    std::default_sentinel_t end() const
    {
        return {};
    }

    /**
     * @brief Gives the count of the elements.
     *
     * The count of an array is the argument of its head (RFC 8949 section 3).
     * The count of a typed array is the count of whole elements in its bytes (RFC 8746 section 2).
     */
    std::uint64_t size() const
    {
        return count;
    }

    void front() const = delete;

private:
    lazy_elements(lazy::top_level_item t, detail::validity::offset const o, std::uint64_t const c,
                  std::uint64_t const tag)
        : top_level(std::move(t)), offset(o), count(c), typed_array_tag(tag)
    {
    }

    lazy::top_level_item top_level;
    detail::validity::offset offset;
    std::uint64_t count;
    std::uint64_t typed_array_tag;

    friend struct lazy;
};

/**
 * @brief The pairs of one map, from cbor::lazy::entries(), in the order of the bytes.
 *
 * It is a forward range, a sized range and a borrowed range.
 * `*it` gives the key in `first` and the value in `second`, or the error of the pair.
 * An iterator holds the owner of the bytes, so it stays valid after the lazy and the view end.
 * `front()` does not compile.
 * When the iterator cannot step over a key or a value, `*it` gives `too_little_data` or another error of the bytes,
 * and each later position gives that error.
 * The view gives at most `size()` values.
 *
 * @code{.example}
 * message: {"a": 1, "b": 2, "c": 3}
 * call: auto const view = doc->entries()
 * result: lazy_entries of 3 pairs: "a": 1, "b": 2, "c": 3
 * call: view->size()
 * result: 3
 * @endcode
 *
 * @snippet doc_reference_lazy.cpp lazy_entries
 * @see cbor::lazy::entries()
 * @see cbor::lazy_elements
 *
 * @ingroup lazy
 */
struct lazy_entries : std::ranges::view_interface<lazy_entries> {
    struct iterator {
        using iterator_concept = std::forward_iterator_tag;
        using value_type = result<std::pair<lazy, lazy>>;
        using difference_type = std::ptrdiff_t;

        iterator() = default;

        value_type operator*() const;

        iterator &operator++();

        iterator operator++(int)
        {
            iterator const before = *this;
            ++*this;
            return before;
        }

        bool operator==(iterator const &) const;

        bool operator==(std::default_sentinel_t) const
        {
            return left == 0;
        }

    private:
        iterator(lazy::top_level_item t, detail::validity::offset k, std::uint64_t l);

        void find_value(detail::cursor at_key);

        lazy::top_level_item top_level;
        detail::validity::offset key{};
        detail::validity::offset value{};
        std::uint64_t left{};
        error failure{};

        std::expected<std::pair<lazy, lazy>, error> entry_or_error() const;

        friend struct lazy_entries;

        friend struct lazy;

        friend class path;
    };

    iterator begin() const
    {
        return iterator{top_level, offset, count};
    }

    std::default_sentinel_t end() const
    {
        return {};
    }

    /**
     * @brief Gives the count of the pairs.
     *
     * The count is the argument of the head of the map (RFC 8949 section 3).
     */
    std::uint64_t size() const
    {
        return count;
    }

    void front() const = delete;

private:
    lazy_entries(lazy::top_level_item t, detail::validity::offset const o, std::uint64_t const c)
        : top_level(std::move(t)), offset(o), count(c)
    {
    }

    lazy::top_level_item top_level;
    detail::validity::offset offset;
    std::uint64_t count;

    friend struct lazy;
};

}

/// @cond
template <>
inline constexpr bool std::ranges::enable_borrowed_range<cbor::lazy_elements> = true;

template <>
inline constexpr bool std::ranges::enable_borrowed_range<cbor::lazy_entries> = true;
/// @endcond

namespace cbor
{

namespace detail
{

class canonical_ids
{
public:
    canonical_ids() = default;
    canonical_ids(canonical_ids const &) = delete;
    canonical_ids &operator=(canonical_ids const &) = delete;
    canonical_ids(canonical_ids &&) = delete;
    canonical_ids &operator=(canonical_ids &&) = delete;

    enum class kind : std::uint8_t {
        positive_integer,
        negative_integer,
        floating,
        nan,
        byte_string,
        text_string,
        tag,
        simple,
        array,
        map,
    };

    struct node {
        kind of;
        std::uint64_t number;
        detail::bytes bytes;
        std::size_t first;
        std::size_t count;
    };

    template <class Message>
    static std::string_view encoded_of(Message const &message)
    {
        if constexpr (std::same_as<Message, std::string_view>)
            return message;
        else
            return message.encoded;
    }

    template <class Message>
    static std::size_t item_at_of(Message const &message, std::size_t const at, budget &work)
    {
        if constexpr (std::same_as<Message, std::string_view>)
            return at;
        else
            return lazy::pass_self_described_cbor_tags(message.encoded, at, work);
    }

    template <class Message>
    taken<std::uint64_t> intern_key(Message const &message, std::size_t at, budget &work);

    taken<std::pair<std::uint64_t, std::size_t>> intern_value(lazy::top_level_item const &source,
                                                              std::size_t at, budget &work);

    template <class First, class Second>
    static taken<bool> keys_equivalent(First const &first, std::size_t first_at, Second const &second,
                                       std::size_t second_at, budget &work);

    std::uint64_t id_of(node const &n)
    {
        auto const [at, added] = ids.try_emplace(n, ids.size());
        if (!added)
            children.resize(n.first);
        return at->second;
    }

    std::size_t children_end() const
    {
        return children.size();
    }

    std::uint64_t id_of(kind const of, std::uint64_t const number, std::span<std::uint64_t const> const items)
    {
        std::size_t const first = children.size();
        children.insert(children.end(), items.begin(), items.end());
        return id_of({of, number, {}, first, items.size()});
    }

    std::uint64_t id_of(std::vector<std::pair<std::uint64_t, std::uint64_t>> key_value_pairs)
    {
        std::ranges::sort(key_value_pairs);
        if (std::ranges::adjacent_find(key_value_pairs, {}, &std::pair<std::uint64_t, std::uint64_t>::first) != key_value_pairs.end())
            mark_unequal();
        std::size_t const first = children.size();
        for (auto const &[key, value] : key_value_pairs) {
            children.push_back(key);
            children.push_back(value);
        }
        return id_of({kind::map, 0, {}, first, children.size() - first});
    }

    void mark_unequal()
    {
        unequal_seen = true;
    }

    bool unequal() const
    {
        return unequal_seen;
    }

private:
    struct order {
        std::vector<std::uint64_t> const &children;

        bool operator()(node const &x, node const &y) const
        {
            if (auto const c = std::tie(x.of, x.number, x.bytes, x.count) <=> std::tie(y.of, y.number, y.bytes, y.count);
                c != 0)
                return c < 0;
            return std::ranges::lexicographical_compare(std::span(children).subspan(x.first, x.count),
                                                        std::span(children).subspan(y.first, y.count));
        }
    };

    std::vector<std::uint64_t> children;
    std::map<node, std::uint64_t, order> ids{order{children}};
    bool unequal_seen = false;
};

}

template <class Message>
detail::taken<std::uint64_t> detail::canonical_ids::intern_key(Message const &message, std::size_t const at,
                                                               budget &work)
{
    if (auto const r = validity::check_recursion_limit(); !r) [[unlikely]]
        return {cursor::fail(r.error()), 0};
    std::string_view const encoded = encoded_of(message);
    std::size_t const item_at = item_at_of(message, at, work);
    auto [content, h] = lazy::read_head_within_limits(lazy::read_from(encoded, item_at, work));
    if (!content) [[unlikely]]
        return {std::move(content), 0};
    std::size_t const content_at = encoded.size() - content.left();
    auto const scalar = [this](kind const of, std::uint64_t const number, detail::bytes const bytes) {
        return id_of({of, number, bytes, children_end(), 0});
    };
    if (detail::heads::is_bignum(h.major, h.argument)) {
        auto [rest, magnitude] =
            lazy::read_byte_string_of_tag(h.argument, lazy::read_from(encoded, content_at, work));
        if (!rest) [[unlikely]]
            return {std::move(rest), 0};
        if (auto const n = lazy::convert_bignum_to_integer(h.argument, magnitude))
            return {std::move(rest), scalar(n->major == major_type::negative_integer ? kind::negative_integer
                                                                                     : kind::positive_integer,
                                            n->argument, {})};
    }
    switch (h.major) {
    case major_type::unsigned_integer:
        return {std::move(content), scalar(kind::positive_integer, h.argument, {})};
    case major_type::negative_integer:
        return {std::move(content), scalar(kind::negative_integer, h.argument, {})};
    case major_type::byte_string:
    case major_type::text_string: {
        auto [rest, s] = std::move(content).take(h.argument);
        if (!rest) [[unlikely]]
            return {std::move(rest), 0};
        return {std::move(rest),
                scalar(h.major == major_type::byte_string ? kind::byte_string : kind::text_string, 0, s)};
    }
    case major_type::array:
    case major_type::map: {
        bool const map = h.major == major_type::map;
        if (auto const r = validity::check_pending_items(h.major, h.info, h.argument, content.left()); !r)
            [[unlikely]]
            return {cursor::fail(r.error()), 0};
        std::vector<std::uint64_t> items;
        std::vector<std::pair<std::uint64_t, std::uint64_t>> key_value_pairs;
        for (std::uint64_t i = 0; i < h.argument; ++i) {
            auto [after_key, key] = intern_key(message, encoded.size() - content.left(), work);
            if (!after_key) [[unlikely]]
                return {std::move(after_key), 0};
            content = std::move(after_key);
            if (!map) {
                items.push_back(key);
                continue;
            }
            auto [after_value, value] = intern_key(message, encoded.size() - content.left(), work);
            if (!after_value) [[unlikely]]
                return {std::move(after_value), 0};
            content = std::move(after_value);
            key_value_pairs.emplace_back(key, value);
        }
        if (map)
            return {std::move(content), id_of(std::move(key_value_pairs))};
        return {std::move(content), id_of(kind::array, 0, items)};
    }
    case major_type::tag: {
        auto [rest, inner] = intern_key(message, content_at, work);
        if (!rest) [[unlikely]]
            return {std::move(rest), 0};
        std::array<std::uint64_t, 1> const item{inner};
        return {std::move(rest), id_of(kind::tag, h.argument, item)};
    }
    case major_type::simple:
        break;
    }
    if (!detail::heads::is_floating_point(h.major, h.info))
        return {std::move(content), scalar(kind::simple, h.argument, {})};
    detail::ieee754::float_key const p = detail::ieee754::float_key_of(h.info, h.argument);
    if (p.nan) {
        constexpr std::uint64_t significand = (std::uint64_t{1} << detail::ieee754::double_precision.significand_bits) - 1u;
        return {std::move(content), scalar(kind::nan, p.widened & significand, {})};
    }
    return {std::move(content),
            scalar(kind::floating, std::bit_cast<std::uint64_t>(p.value == 0.0 ? 0.0 : p.value), {})};
}

template <class First, class Second>
detail::taken<bool> detail::canonical_ids::keys_equivalent(First const &first, std::size_t const first_at,
                                                           Second const &second, std::size_t const second_at,
                                                           budget &work)
{
    if (auto const r = validity::check_recursion_limit(); !r) [[unlikely]]
        return {cursor::fail(r.error()), false};
    std::string_view const a = encoded_of(first);
    std::string_view const b = encoded_of(second);
    auto [x, h] = lazy::read_head_within_limits(
        lazy::read_from(a, lazy::pass_self_described_cbor_tags(a, first_at, work), work));
    if (!x) [[unlikely]]
        return {std::move(x), false};
    auto [y, k] = lazy::read_head_within_limits(
        lazy::read_from(b, lazy::pass_self_described_cbor_tags(b, second_at, work), work));
    if (!y) [[unlikely]]
        return {std::move(y), false};
    std::size_t const x_at = a.size() - x.left();
    std::size_t const y_at = b.size() - y.left();
    if (h.major != k.major || detail::heads::is_bignum(h.major, h.argument)) [[unlikely]] {
        auto const integer_of =
            [&work](std::string_view const encoded, detail::heads::head const n,
                    std::size_t const content_at) -> taken<std::optional<detail::heads::head>> {
            cursor content = lazy::read_from(encoded, content_at, work);
            if (n.major == major_type::unsigned_integer || n.major == major_type::negative_integer)
                return {std::move(content), n};
            if (!detail::heads::is_bignum(n.major, n.argument))
                return {std::move(content), std::nullopt};
            auto [rest, magnitude] = lazy::read_byte_string_of_tag(n.argument, std::move(content));
            if (!rest) [[unlikely]]
                return {std::move(rest), std::nullopt};
            return {std::move(rest), lazy::convert_bignum_to_integer(n.argument, magnitude)};
        };
        auto const [x_rest, x_value] = integer_of(a, h, x_at);
        if (!x_rest) [[unlikely]]
            return {cursor::fail(x_rest.kind()), false};
        auto const [y_rest, y_value] = integer_of(b, k, y_at);
        if (!y_rest) [[unlikely]]
            return {cursor::fail(y_rest.kind()), false};
        if (x_value && y_value)
            return {std::move(x), x_value->major == y_value->major && x_value->argument == y_value->argument};
        if (h.major != k.major)
            return {std::move(x), false};
    }
    switch (h.major) {
    case major_type::unsigned_integer:
    case major_type::negative_integer:
        return {std::move(x), h.argument == k.argument};
    case major_type::byte_string:
    case major_type::text_string: {
        auto [x_rest, s] = std::move(x).take(h.argument);
        if (!x_rest) [[unlikely]]
            return {std::move(x_rest), false};
        auto [y_rest, t] = std::move(y).take(k.argument);
        if (!y_rest) [[unlikely]]
            return {std::move(y_rest), false};
        return {std::move(x_rest), s == t};
    }
    case major_type::array: {
        if (h.argument != k.argument)
            return {std::move(x), false};
        if (auto const r = validity::check_pending_items(h.major, h.info, h.argument, x.left()); !r)
            [[unlikely]]
            return {cursor::fail(r.error()), false};
        if (auto const r = validity::check_pending_items(k.major, k.info, k.argument, y.left()); !r)
            [[unlikely]]
            return {cursor::fail(r.error()), false};
        for (std::uint64_t i = 0; i < h.argument; ++i) {
            auto equal = keys_equivalent(first, a.size() - x.left(), second, b.size() - y.left(), work);
            if (!equal.rest || !equal.value)
                return equal;
            x = well_formedness::skip_item<true>(std::move(x));
            if (!x) [[unlikely]]
                return {std::move(x), false};
            y = well_formedness::skip_item<true>(std::move(y));
            if (!y) [[unlikely]]
                return {std::move(y), false};
        }
        return {std::move(x), true};
    }
    case major_type::map: {
        if (h.argument != k.argument)
            return {std::move(x), false};
        canonical_ids ids;
        auto [x_rest, x_id] = ids.intern_key(first, first_at, work);
        if (!x_rest) [[unlikely]]
            return {std::move(x_rest), false};
        auto [y_rest, y_id] = ids.intern_key(second, second_at, work);
        if (!y_rest) [[unlikely]]
            return {std::move(y_rest), false};
        return {std::move(x_rest), x_id == y_id};
    }
    case major_type::tag:
        if (h.argument != k.argument)
            return {std::move(x), false};
        return keys_equivalent(first, x_at, second, y_at, work);
    case major_type::simple:
        break;
    }
    bool const h_float = detail::heads::is_floating_point(h.major, h.info);
    bool const k_float = detail::heads::is_floating_point(k.major, k.info);
    if (h_float != k_float)
        return {std::move(x), false};
    if (!h_float)
        return {std::move(x), h.argument == k.argument};
    detail::ieee754::float_key const p = detail::ieee754::float_key_of(h.info, h.argument);
    detail::ieee754::float_key const q = detail::ieee754::float_key_of(k.info, k.argument);
    if (p.nan || q.nan) {
        constexpr std::uint64_t significand =
            (std::uint64_t{1} << detail::ieee754::double_precision.significand_bits) - 1u;
        return {std::move(x), p.nan && q.nan && (p.widened & significand) == (q.widened & significand)};
    }
    return {std::move(x), p.value == q.value};
}

template <class T>
std::expected<T, error> lazy::finish(detail::taken<T> read)
{
    if (!read.rest) [[unlikely]]
        return std::unexpected(read.rest.kind());
    return std::move(read.value);
}

inline detail::cursor lazy::read_from(std::string_view const encoded, std::size_t const offset,
                                      detail::budget &work) noexcept
{
    return detail::cursor::over(encoded, work).skip(offset);
}

inline std::string_view lazy::substr(std::string_view const bytes, std::size_t const at,
                                     std::size_t const size) noexcept
{
    return detail::read_with_new_budget(bytes, [at, size](detail::cursor whole, detail::budget &) noexcept {
        return std::move(whole).skip(at).take(size).value.text();
    });
}

inline detail::taken<detail::heads::head> lazy::read_head_within_limits(detail::cursor c) noexcept
{
    auto [rest, h] = detail::read_head(std::move(c));
    if (!rest) [[unlikely]]
        return {std::move(rest), detail::heads::head{}};
    auto const major = static_cast<major_type>(h.major());
    if (error const exceeded = detail::validity::check_argument<true>(major, h.argument).error_or(error{});
        exceeded != error{}) [[unlikely]]
        return {detail::cursor::fail(exceeded), detail::heads::head{}};
    return {std::move(rest), detail::heads::head{major, static_cast<std::uint8_t>(h.info()), h.argument}};
}

inline std::size_t lazy::pass_self_described_cbor_tags(std::string_view const encoded, std::size_t at,
                                                       detail::budget &work) noexcept
{
    for (;;) {
        auto const [rest, h] = detail::read_head(read_from(encoded, at, work));
        if (!rest || static_cast<major_type>(h.major()) != major_type::tag ||
            !detail::validity::is_self_described_cbor_tag(h.argument))
            return at;
        at = encoded.size() - rest.left();
    }
}

inline detail::taken<lazy::resolved> lazy::resolve_container(top_level_item source, std::size_t offset,
                                                             detail::budget &work)
{
    for (;;) {
        std::size_t at = offset;
        auto [rest, h] = read_head_within_limits(read_from(source.encoded, at, work));
        while (h.major == major_type::tag && detail::validity::is_self_described_cbor_tag(h.argument)) [[unlikely]] {
            at = source.encoded.size() - rest.left();
            auto [after_tag, tagged] = read_head_within_limits(std::move(rest));
            rest = std::move(after_tag);
            h = tagged;
        }
        if (!rest) [[unlikely]]
            return {std::move(rest), resolved{}};
        if (h.major != major_type::tag ||
            h.argument != std::to_underlying(rfc8949::tag_number::encoded_cbor_data_item)) {
            std::size_t const content_at = source.encoded.size() - rest.left();
            return {std::move(rest),
                    resolved{std::move(source), h, content_at, detail::validity::offset{at}}};
        }
        auto [after, embedded] = read_byte_string_of_tag(h.argument, std::move(rest));
        if (!after) [[unlikely]]
            return {std::move(after), resolved{}};
        source.encoded = embedded.text();
        offset = 0;
    }
}

inline detail::taken<lazy::resolved> lazy::resolve_tag_content(top_level_item source, std::size_t offset,
                                                               detail::budget &work)
{
    for (;;) {
        auto [rest, found] = resolve_container(std::move(source), offset, work);
        if (!rest) [[unlikely]]
            return {std::move(rest), resolved{}};
        if (found.h.major != major_type::tag || !detail::heads::is_tag_passed(found.h.argument)) [[likely]] {
            if (error const c = detail::validity::check_pending_items(found.h.major, found.h.info,
                                                                      found.h.argument, rest.left())
                                    .error_or(error{});
                c != error{}) [[unlikely]]
                return {detail::cursor::fail(c), resolved{}};
            return {std::move(rest), std::move(found)};
        }
        offset = found.content_at;
        source = std::move(found.source);
    }
}

inline detail::heads::head lazy::head_of_typed_array_element(std::uint64_t const tag,
                                                             detail::bytes const element) noexcept
{
    std::size_t const size = element.size();
    bool const floating = (tag >> std::to_underlying(rfc8746::bit_field::f) & 1) != 0;
    bool const signed_integer = (tag >> std::to_underlying(rfc8746::bit_field::s) & 1) != 0;
    bool const little_endian = (tag >> std::to_underlying(rfc8746::bit_field::e) & 1) != 0;
    std::uint64_t wire = 0;
    if (!element.big_endian(wire)) [[unlikely]]
        wire = 0;
    std::uint64_t const bits =
        little_endian ? std::byteswap(wire) >> (detail::bits_per_byte * (sizeof(std::uint64_t) - size))
                      : wire;
    if (floating) {
        auto const info = size == sizeof(std::uint16_t) ? rfc8949::simple_information::half_precision_float
                          : size == sizeof(std::uint32_t)
                              ? rfc8949::simple_information::single_precision_float
                              : rfc8949::simple_information::double_precision_float;
        return {major_type::simple, std::to_underlying(info), bits};
    }
    std::uint64_t const sign = std::uint64_t{1} << (size * detail::bits_per_byte - 1);
    if (signed_integer && (bits & sign) != 0) {
        std::uint64_t const argument = ~(bits | ~(sign - 1));
        return {major_type::negative_integer, detail::heads::preferred_argument_info(argument), argument};
    }
    return {major_type::unsigned_integer, detail::heads::preferred_argument_info(bits), bits};
}

inline detail::taken<lazy::resolved> lazy::resolve(lazy const &node, detail::budget &work)
{
    if (node.typed_array_tag == 0) [[likely]]
        return resolve_tag_content(node.top_level, node.offset, work);
    std::size_t const size = detail::validity::typed_array_element_size(node.typed_array_tag);
    auto [rest, element] = read_from(node.top_level.encoded, node.offset, work).take(size);
    if (!rest) [[unlikely]]
        return {std::move(rest), resolved{}};
    if (size > sizeof(std::uint64_t)) [[unlikely]]
        return {detail::cursor::fail(error::incorrect_type), resolved{}};
    return {std::move(rest),
            resolved{node.top_level, head_of_typed_array_element(node.typed_array_tag, element),
                     node.top_level.encoded.size(), detail::validity::offset{node.offset}}};
}

inline detail::taken<lazy::typed_array_bytes> lazy::read_typed_array_bytes(resolved const &found,
                                                                           detail::budget &work)
{
    if (found.h.major != major_type::tag) [[unlikely]]
        return {detail::cursor::fail(error::incorrect_type), typed_array_bytes{}};
    if (error const r = detail::validity::check_typed_array(found.h.argument, 0).error_or(error{});
        r != error{}) [[unlikely]]
        return {detail::cursor::fail(r), typed_array_bytes{}};
    auto [rest, r] = read_head_within_limits(read_from(found.source.encoded, found.content_at, work));
    if (!rest) [[unlikely]]
        return {std::move(rest), typed_array_bytes{}};
    if (error const c = detail::validity::check_typed_array_content(found.h.argument, r.major, r.argument)
                            .error_or(error{});
        c != error{}) [[unlikely]]
        return {detail::cursor::fail(c), typed_array_bytes{}};
    std::size_t const offset = found.source.encoded.size() - rest.left();
    auto [after, bytes] = std::move(rest).take(r.argument);
    return {std::move(after), typed_array_bytes{offset, bytes}};
}

inline detail::taken<detail::bytes> lazy::read_byte_string_of_tag(std::uint64_t const tag,
                                                                  detail::cursor content) noexcept
{
    auto [rest, r] = read_head_within_limits(std::move(content));
    if (!rest) [[unlikely]]
        return {std::move(rest), detail::bytes{}};
    if (error const c = detail::validity::check_tag_content(tag, r.major).error_or(error{}); c != error{})
        [[unlikely]]
        return {detail::cursor::fail(c), detail::bytes{}};
    return std::move(rest).take(r.argument);
}

inline std::optional<detail::heads::head>
lazy::convert_bignum_to_integer(std::uint64_t const tag, detail::bytes const magnitude) noexcept
{
    std::uint64_t n = 0;
    if (!magnitude.big_endian(n))
        return std::nullopt;
    return detail::heads::head{tag == std::to_underlying(rfc8949::tag_number::negative_bignum)
                                   ? major_type::negative_integer
                                   : major_type::unsigned_integer,
                               detail::heads::preferred_argument_info(n), n};
}

inline detail::taken<bool> lazy::integer_key_equivalent(detail::cursor content, detail::heads::head const &k,
                                                        detail::heads::head const &key) noexcept
{
    if (!detail::heads::is_bignum(k.major, k.argument)) [[likely]]
        return {std::move(content), k.argument == key.argument && k.major == key.major};
    auto [rest, magnitude] = read_byte_string_of_tag(k.argument, std::move(content));
    if (!rest) [[unlikely]]
        return {std::move(rest), false};
    auto const n = convert_bignum_to_integer(k.argument, magnitude);
    return {std::move(rest), n && n->argument == key.argument && n->major == key.major};
}

template <class T>
detail::taken<T> lazy::read_scalar(detail::heads::head h, detail::cursor content) noexcept
{
    if constexpr (detail::integer<T> || std::floating_point<T>) {
        if (detail::heads::is_bignum(h.major, h.argument)) [[unlikely]] {
            auto [rest, magnitude] = read_byte_string_of_tag(h.argument, std::move(content));
            if (!rest) [[unlikely]]
                return {std::move(rest), T{}};
            auto const n = convert_bignum_to_integer(h.argument, magnitude);
            if (!n) [[unlikely]]
                return {detail::cursor::fail(error::number_out_of_range), T{}};
            h = *n;
            content = std::move(rest);
        }
        bool const negative = h.major == major_type::negative_integer;
        if (h.major == major_type::unsigned_integer || negative) {
            if (error const c =
                    detail::validity::check_number_range<T>(negative, h.argument).error_or(error{});
                c != error{}) [[unlikely]]
                return {detail::cursor::fail(c), T{}};
            return {std::move(content), negative
                                            ? detail::heads::subtract_argument_from_minus_one<T>(h.argument)
                                            : static_cast<T>(h.argument)};
        }
        if constexpr (std::floating_point<T>) {
            if (!detail::heads::is_floating_point(h.major, h.info)) [[unlikely]]
                return {detail::cursor::fail(error::incorrect_type), T{}};
            if constexpr (std::same_as<T, float>)
                if (!detail::ieee754::float_holds(h.info, h.argument)) [[unlikely]]
                    return {detail::cursor::fail(error::number_out_of_range), T{}};
            return {std::move(content), detail::ieee754::decode_float<T>(h.info, h.argument)};
        } else {
            return {detail::cursor::fail(error::incorrect_type), T{}};
        }
    } else if constexpr (std::same_as<T, bool>) {
        if (!detail::heads::is_boolean(h)) [[unlikely]]
            return {detail::cursor::fail(error::incorrect_type), T{}};
        return {std::move(content), h.info == std::to_underlying(simple_value::true_value)};
    } else if constexpr (std::same_as<T, simple_value>) {
        if (!detail::heads::is_simple_value(h)) [[unlikely]]
            return {detail::cursor::fail(error::incorrect_type), T{}};
        if (error const c = detail::validity::check_simple_value(h.info, h.argument).error_or(error{});
            c != error{}) [[unlikely]]
            return {detail::cursor::fail(c), T{}};
        return {std::move(content), static_cast<simple_value>(h.argument)};
    } else if constexpr (std::same_as<T, std::nullptr_t>) {
        if (!detail::heads::is_null(h)) [[unlikely]]
            return {detail::cursor::fail(error::incorrect_type), T{}};
        return {std::move(content), nullptr};
    } else {
        bool const text = std::same_as<T, std::string_view>;
        if (h.major != (text ? major_type::text_string : major_type::byte_string)) [[unlikely]]
            return {detail::cursor::fail(error::incorrect_type), T{}};
        auto [rest, run] = std::move(content).take(h.argument);
        if constexpr (std::same_as<T, std::string_view>)
            return {std::move(rest), run.text()};
        else
            return {std::move(rest), run.span()};
    }
}

template <class T>
detail::taken<T> lazy::read_value(lazy const &node, detail::budget &work)
{
    if constexpr (std::is_same_v<T, std::span<std::byte const>>) {
        if (node.typed_array_tag != 0) {
            auto [rest, element] =
                read_from(node.top_level.encoded, node.offset, work)
                    .take(detail::validity::typed_array_element_size(node.typed_array_tag));
            return {std::move(rest), element.span()};
        }
    }
#ifdef __STDCPP_FLOAT128_T__
    if constexpr (std::is_same_v<T, std::float128_t>) {
        if (node.typed_array_tag != std::to_underlying(rfc8746::tag_number::float128_big_endian) &&
            node.typed_array_tag != std::to_underlying(rfc8746::tag_number::float128_little_endian))
            [[unlikely]]
            return {detail::cursor::fail(error::incorrect_type), T{}};
        auto [rest, element] =
            read_from(node.top_level.encoded, node.offset, work).take<sizeof(std::float128_t)>();
        if (!rest) [[unlikely]]
            return {std::move(rest), T{}};
        auto const first =
            element.template part<0, sizeof(std::uint64_t)>().template big_endian<std::uint64_t>();
        auto const second = element.template part<sizeof(std::uint64_t), sizeof(std::uint64_t)>()
                                .template big_endian<std::uint64_t>();
        bool const little_endian =
            node.typed_array_tag == std::to_underlying(rfc8746::tag_number::float128_little_endian);
        uint128 const high = little_endian ? std::byteswap(second) : first;
        uint128 const low = little_endian ? std::byteswap(first) : second;
        return {std::move(rest),
                std::bit_cast<std::float128_t>(high << std::numeric_limits<std::uint64_t>::digits | low)};
    } else {
#endif
        auto [rest, found] = resolve(node, work);
        if (!rest) [[unlikely]]
            return {std::move(rest), T{}};
        if constexpr (std::is_same_v<T, typed_array>) {
            auto [after, bytes] = read_typed_array_bytes(found, work);
            return {std::move(after), typed_array{found.h.argument, bytes.bytes.span()}};
        } else {
            return read_scalar<T>(found.h, read_from(found.source.encoded, found.content_at, work));
        }
#ifdef __STDCPP_FLOAT128_T__
    }
#endif
}

template <std::integral Index>
detail::taken<lazy> lazy::select_index(resolved const &found, Index const i, detail::budget &work)
{
    if (detail::heads::is_typed_array(found.h)) {
        auto [rest, bytes] = read_typed_array_bytes(found, work);
        if (!rest) [[unlikely]]
            return {std::move(rest), lazy{}};
        std::size_t const size = detail::validity::typed_array_element_size(found.h.argument);
        auto const position = detail::validity::check_index(i, bytes.bytes.size() / size);
        if (!position) [[unlikely]]
            return {detail::cursor::fail(position.error()), lazy{}};
        return {std::move(rest),
                lazy{found.source,
                     bytes.offset + static_cast<std::size_t>(std::to_underlying(*position)) * size,
                     found.h.argument}};
    }
    if (found.h.major != major_type::array) [[unlikely]]
        return {detail::cursor::fail(error::not_indexable), lazy{}};
    auto const position = detail::validity::check_index(i, found.h.argument);
    if (!position) [[unlikely]]
        return {detail::cursor::fail(position.error()), lazy{}};
    detail::cursor c = read_from(found.source.encoded, found.content_at, work);
    for (std::uint64_t skipped = 0; skipped < std::to_underlying(*position); ++skipped) {
        c = detail::well_formedness::skip_item<false>(std::move(c));
        if (!c) [[unlikely]]
            return {std::move(c), lazy{}};
    }
    std::size_t const element = found.source.encoded.size() - c.left();
    auto [rest, target] = read_head_within_limits(std::move(c));
    return {std::move(rest), lazy{found.source, element, {}}};
}

template <class Key>
    requires std::same_as<Key, std::string_view> || std::same_as<Key, detail::heads::head>
detail::taken<lazy> lazy::find_key(resolved const &found, Key const key, detail::budget &work)
{
    if (detail::heads::is_typed_array(found.h)) [[unlikely]]
        if (auto bytes = read_typed_array_bytes(found, work); !bytes.rest) [[unlikely]]
            return {std::move(bytes.rest), lazy{}};
    if (found.h.major != major_type::map) [[unlikely]]
        return {detail::cursor::fail(error::not_indexable), lazy{}};
    std::size_t const size = found.source.encoded.size();
    std::size_t key_at = found.content_at;
    [[maybe_unused]] detail::bytes wanted;
    if constexpr (std::same_as<Key, std::string_view>)
        wanted = detail::cursor::over(key, work).take(key.size()).value;
    for (std::uint64_t left = found.h.argument; left != 0; --left) {
        detail::cursor after_key =
            detail::well_formedness::skip_item<false>(read_from(found.source.encoded, key_at, work));
        if (!after_key) [[unlikely]]
            return {std::move(after_key), lazy{}};
        if (after_key.left() < detail::head::initial_byte_size) [[unlikely]]
            return {detail::cursor::fail(error::too_little_data), lazy{}};
        std::size_t const value_at = size - after_key.left();
        auto [content, k] = read_head_within_limits(read_from(
            found.source.encoded, pass_self_described_cbor_tags(found.source.encoded, key_at, work), work));
        if (!content) [[unlikely]]
            return {std::move(content), lazy{}};
        bool equal = false;
        if constexpr (std::same_as<Key, std::string_view>) {
            if (k.major == major_type::text_string) {
                auto [rest, text] = std::move(content).take(k.argument);
                if (!rest) [[unlikely]]
                    return {std::move(rest), lazy{}};
                equal = text == wanted;
            }
        } else {
            auto [rest, same] = integer_key_equivalent(std::move(content), k, key);
            if (!rest) [[unlikely]]
                return {std::move(rest), lazy{}};
            equal = same;
        }
        if (equal)
            return {std::move(after_key), lazy{found.source, value_at, {}}};
        detail::cursor after_value = detail::well_formedness::skip_item<false>(std::move(after_key));
        if (!after_value) [[unlikely]]
            return {std::move(after_value), lazy{}};
        key_at = size - after_value.left();
    }
    return {detail::cursor::fail(error::key_not_found), lazy{}};
}

inline detail::taken<lazy> lazy::select_integer_key_or_index(lazy const &node, detail::heads::head const &key,
                                                             bool const argument_fits, detail::budget &work)
{
    auto [rest, found] = resolve(node, work);
    if (!rest) [[unlikely]]
        return {std::move(rest), lazy{}};
    if (found.h.major == major_type::map) {
        if (!argument_fits) [[unlikely]]
            return {detail::cursor::fail(error::key_not_found), lazy{}};
        return find_key(found, key, work);
    }
    if (!argument_fits || key.major == major_type::negative_integer) [[unlikely]] {
        if (found.h.major == major_type::array || detail::heads::is_typed_array(found.h))
            return {detail::cursor::fail(error::index_out_of_bounds), lazy{}};
        return {detail::cursor::fail(error::not_indexable), lazy{}};
    }
    return select_index(found, key.argument, work);
}

inline detail::taken<lazy::children> lazy::read_elements(lazy const &node, detail::budget &work)
{
    auto [rest, found] = resolve(node, work);
    if (!rest) [[unlikely]]
        return {std::move(rest), children{}};
    if (detail::heads::is_typed_array(found.h)) {
        auto [after, bytes] = read_typed_array_bytes(found, work);
        return {std::move(after),
                children{found.source, bytes.offset,
                         bytes.bytes.size() / detail::validity::typed_array_element_size(found.h.argument),
                         found.h.argument}};
    }
    if (found.h.major != major_type::array) [[unlikely]]
        return {detail::cursor::fail(error::not_indexable), children{}};
    return {std::move(rest), children{found.source, found.content_at, found.h.argument, {}}};
}

inline detail::taken<lazy::children> lazy::read_entries(lazy const &node, detail::budget &work)
{
    auto [rest, found] = resolve(node, work);
    if (!rest) [[unlikely]]
        return {std::move(rest), children{}};
    if (found.h.major != major_type::map) [[unlikely]]
        return {detail::cursor::fail(error::not_indexable), children{}};
    return {std::move(rest), children{found.source, found.content_at, found.h.argument, {}}};
}

inline std::expected<lazy, error> lazy_elements::iterator::element_or_error() const
{
    if (failure != error{}) [[unlikely]]
        return std::unexpected(failure);
    return lazy{top_level, std::to_underlying(offset), typed_array_tag};
}

inline lazy_elements::iterator::value_type lazy_elements::iterator::operator*() const
{
    return value_type(element_or_error());
}

inline bool lazy_elements::iterator::operator==(iterator const &other) const
{
    return offset == other.offset && typed_array_tag == other.typed_array_tag && left == other.left &&
           failure == other.failure &&
           top_level.encoded.data() == other.top_level.encoded.data();
}

inline lazy_elements::iterator &lazy_elements::iterator::operator++()
{
    if (failure != error{}) [[unlikely]] {
        --left;
        return *this;
    }
    if (typed_array_tag != 0) {
        offset = detail::validity::next(offset, detail::validity::typed_array_element_size(typed_array_tag));
        --left;
        return *this;
    }
    detail::cursor const after = detail::read_with_new_budget(
        top_level.encoded,
        [at = std::to_underlying(offset)](detail::cursor whole, detail::budget &) noexcept {
            return detail::well_formedness::skip_item<false>(std::move(whole).skip(at));
        });
    --left;
    if (!after) [[unlikely]] {
        failure = after.kind();
        return *this;
    }
    offset = detail::validity::offset{top_level.encoded.size() - after.left()};
    if (left > after.left()) [[unlikely]]
        failure = error::too_little_data;
    return *this;
}

inline void lazy_entries::iterator::find_value(detail::cursor at_key)
{
    if (left == 0)
        return;
    detail::cursor const after = detail::well_formedness::skip_item<false>(std::move(at_key));
    if (!after) [[unlikely]] {
        failure = after.kind();
        return;
    }
    if (after.left() < detail::head::initial_byte_size) [[unlikely]] {
        failure = error::too_little_data;
        return;
    }
    value = detail::validity::offset{top_level.encoded.size() - after.left()};
}

inline lazy_entries::iterator::iterator(lazy::top_level_item t, detail::validity::offset const k,
                                        std::uint64_t const l)
    : top_level(std::move(t)), key(k), value(k), left(l)
{
    detail::read_with_new_budget(top_level.encoded, [this](detail::cursor whole, detail::budget &) noexcept {
        find_value(std::move(whole).skip(std::to_underlying(key)));
    });
}

inline std::expected<std::pair<lazy, lazy>, error> lazy_entries::iterator::entry_or_error() const
{
    if (failure != error{}) [[unlikely]]
        return std::unexpected(failure);
    return std::pair{lazy{top_level, std::to_underlying(key), {}}, lazy{top_level, std::to_underlying(value), {}}};
}

inline lazy_entries::iterator::value_type lazy_entries::iterator::operator*() const
{
    return value_type(entry_or_error());
}

inline bool lazy_entries::iterator::operator==(iterator const &other) const
{
    return key == other.key && value == other.value && left == other.left && failure == other.failure &&
           top_level.encoded.data() == other.top_level.encoded.data();
}

inline lazy_entries::iterator &lazy_entries::iterator::operator++()
{
    if (failure != error{}) [[unlikely]] {
        --left;
        return *this;
    }
    detail::read_with_new_budget(top_level.encoded, [this](detail::cursor whole, detail::budget &) noexcept {
        detail::cursor after =
            detail::well_formedness::skip_item<false>(std::move(whole).skip(std::to_underlying(value)));
        --left;
        if (!after) [[unlikely]] {
            failure = after.kind();
            return;
        }
        key = detail::validity::offset{top_level.encoded.size() - after.left()};
        find_value(std::move(after));
    });
    return *this;
}

inline void lazy::throw_logic_error_if_no_top_level(char const *const message) const
{
    detail::validity::throw_logic_error_if(top_level.encoded.data() == nullptr, message);
}

inline std::string_view lazy::encoded() const
{
    return detail::read_with_new_budget(top_level.encoded,
                                        [at = offset](detail::cursor whole, detail::budget &) noexcept {
                                            std::size_t const from = std::min(at, whole.left());
                                            detail::cursor rest = std::move(whole).skip(from);
                                            std::size_t const size = rest.left();
                                            return std::move(rest).take(size).value.text();
                                        });
}

template <borrowed_range_of_bytes Encoded>
CBOR_ALWAYS_INLINE inline result<lazy> lazy::view(std::shared_ptr<void const> owner, Encoded const &encoded)
{
    return result<lazy>(view_top_level_item(std::move(owner), encoded));
}

template <owning_range_of_bytes Encoded>
CBOR_ALWAYS_INLINE inline result<lazy> lazy::view(std::shared_ptr<Encoded const> owner)
{
    return result<lazy>(view_top_level_item(std::move(owner)));
}

template <owning_range_of_bytes Encoded>
result<lazy> lazy::adopt(Encoded &&encoded)
{
    return result<lazy>(view_top_level_item(std::make_shared<Encoded const>(std::move(encoded))));
}

template <borrowed_range_of_bytes Encoded>
CBOR_ALWAYS_INLINE inline lazy lazy::view_top_level_item(std::shared_ptr<void const> owner,
                                                         Encoded const &encoded)
{
    detail::validity::throw_logic_error_if_empty(
        owner, "cbor::lazy::view: the owner of the encoded data item is empty");
    std::string_view const content =
        detail::dom::decoder::self_described_cbor_content(detail::chars_of(encoded));
    return lazy{lazy::top_level_item{std::move(owner), content}, 0, {}};
}

template <owning_range_of_bytes Encoded>
CBOR_ALWAYS_INLINE inline lazy lazy::view_top_level_item(std::shared_ptr<Encoded const> owner)
{
    detail::validity::throw_logic_error_if_null(owner, "cbor::lazy::view: the encoded data item is null");
    std::string_view const bytes = detail::chars_of(*owner);
    return view_top_level_item(std::shared_ptr<void const>(std::move(owner)), bytes);
}

inline std::expected<lazy::resolved, error> lazy::resolve_or_error() const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    return detail::read_with_new_budget(top_level.encoded, [this](detail::cursor, detail::budget &work) {
        return finish(resolve(*this, work));
    });
}

inline result<std::uint64_t> lazy::size() const
{
    return result<std::uint64_t>(size_or_error());
}

inline std::expected<std::uint64_t, error> lazy::size_or_error() const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    return detail::read_with_new_budget(
        top_level.encoded,
        [this](detail::cursor, detail::budget &work) -> std::expected<std::uint64_t, error> {
            auto [rest, found] = resolve(*this, work);
            if (!rest) [[unlikely]]
                return std::unexpected(rest.kind());
            if (detail::heads::is_typed_array(found.h)) {
                auto const [after, bytes] = read_typed_array_bytes(found, work);
                if (!after) [[unlikely]]
                    return std::unexpected(after.kind());
                return bytes.bytes.size() / detail::validity::typed_array_element_size(found.h.argument);
            }
            if (found.h.major != major_type::array && found.h.major != major_type::map) [[unlikely]]
                return std::unexpected(error::not_indexable);
            return found.h.argument;
        });
}

inline result<bool> lazy::empty() const
{
    auto const count = size_or_error();
    if (!count) [[unlikely]]
        return result<bool>(std::unexpect, count.error());
    return result<bool>(*count == 0);
}

inline result<cbor::type> lazy::type() const
{
    return result<cbor::type>(type_or_error());
}

inline std::expected<cbor::type, error> lazy::type_or_error() const
{
    throw_logic_error_if_no_top_level("cbor::lazy::type: the lazy holds no top-level item");
    return detail::read_with_new_budget(
        top_level.encoded, [this](detail::cursor, detail::budget &work) -> std::expected<cbor::type, error> {
            if (typed_array_tag != 0) [[unlikely]] {
                auto const [rest, found] = resolve(*this, work);
                if (!rest) [[unlikely]]
                    return std::unexpected(rest.kind());
                return detail::heads::type_of(found.h.major, found.h.info, found.h.argument);
            }
            auto [content, h] = read_head_within_limits(read_from(top_level.encoded, offset, work));
            if (!content) [[unlikely]]
                return std::unexpected(content.kind());
            cbor::type const of_head = detail::heads::type_of(h.major, h.info, h.argument);
            if (!detail::heads::is_bignum(h.major, h.argument)) [[likely]]
                return of_head;
            detail::fixed<detail::head::initial_byte_size> first;
            if (!content.peek(first)) [[unlikely]]
                return std::unexpected(error::too_little_data);
            detail::head const initial{0, std::to_integer<std::uint8_t>(first.byte<0>())};
            auto const major = static_cast<major_type>(initial.major());
            if (initial.info() == detail::head::indefinite_length && major != major_type::unsigned_integer &&
                major != major_type::negative_integer && major != major_type::tag)
                return of_head;
            auto [rest, c] = read_head_within_limits(std::move(content));
            if (!rest) [[unlikely]]
                return std::unexpected(rest.kind());
            if (c.major != major_type::byte_string)
                return of_head;
            auto const [after, magnitude] = std::move(rest).take(c.argument);
            if (!after) [[unlikely]]
                return std::unexpected(after.kind());
            auto const n = convert_bignum_to_integer(h.argument, magnitude);
            if (!n)
                return of_head;
            return detail::heads::type_of(n->major, n->info, n->argument);
        });
}

inline result<lazy> lazy::at(std::string_view const key) const
{
    return result<lazy>(at_or_error(key));
}

inline std::expected<lazy, error> lazy::at_or_error(std::string_view const key) const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    return detail::read_with_new_budget(
        top_level.encoded, [this, key](detail::cursor, detail::budget &work) -> std::expected<lazy, error> {
            auto const [rest, found] = resolve(*this, work);
            if (!rest) [[unlikely]]
                return std::unexpected(rest.kind());
            return finish(find_key(found, key, work));
        });
}

template <class Integer>
    requires(detail::integer<Integer> && !std::same_as<Integer, bool> && !std::same_as<Integer, char> &&
             !std::same_as<Integer, wchar_t> && !std::same_as<Integer, char8_t> &&
             !std::same_as<Integer, char16_t> && !std::same_as<Integer, char32_t>)
result<lazy> lazy::at(Integer const key_or_index) const
{
    return result<lazy>(at_or_error(key_or_index));
}

template <class Integer>
    requires(detail::integer<Integer> && !std::same_as<Integer, bool> && !std::same_as<Integer, char> &&
             !std::same_as<Integer, wchar_t> && !std::same_as<Integer, char8_t> &&
             !std::same_as<Integer, char16_t> && !std::same_as<Integer, char32_t>)
std::expected<lazy, error> lazy::at_or_error(Integer const key_or_index) const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    bool const argument_fits = detail::validity::check_integer_argument_range(key_or_index).has_value();
    detail::heads::head const key =
        argument_fits ? detail::heads::preferred_head_of_integer(key_or_index) : detail::heads::head{};
    return detail::read_with_new_budget(
        top_level.encoded, [this, &key, argument_fits](detail::cursor, detail::budget &work) {
            return finish(select_integer_key_or_index(*this, key, argument_fits, work));
        });
}

template <class T>
    requires scalar_result<T> || view_result<T> || std::same_as<T, float> || std::same_as<T, std::string>
result<std::conditional_t<view_result<T>, ref<T>, T>> lazy::get() const
{
    return result<std::conditional_t<view_result<T>, ref<T>, T>>(get_or_error<T>());
}

template <class T>
    requires scalar_result<T> || view_result<T> || std::same_as<T, float> || std::same_as<T, std::string>
std::expected<std::conditional_t<view_result<T>, ref<T>, T>, error> lazy::get_or_error() const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    using read_type = std::conditional_t<std::same_as<T, std::string>, std::string_view, T>;
    auto read = detail::read_with_new_budget(top_level.encoded, [this](detail::cursor, detail::budget &work) {
        return finish(read_value<read_type>(*this, work));
    });
    if (!read) [[unlikely]]
        return std::unexpected(read.error());
    if constexpr (view_result<T>)
        return ref<T>(top_level.owner, *read);
    else
        return T(*read);
}

inline result<lazy_elements> lazy::elements() const
{
    return result<lazy_elements>(elements_or_error());
}

inline std::expected<lazy_elements, error> lazy::elements_or_error() const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    auto const found =
        detail::read_with_new_budget(top_level.encoded, [this](detail::cursor, detail::budget &work) {
            return finish(read_elements(*this, work));
        });
    if (!found) [[unlikely]]
        return std::unexpected(found.error());
    return lazy_elements(found->source, detail::validity::offset{found->offset}, found->count,
                         found->typed_array_tag);
}

inline result<lazy_entries> lazy::entries() const
{
    return result<lazy_entries>(entries_or_error());
}

inline std::expected<lazy_entries, error> lazy::entries_or_error() const
{
    throw_logic_error_if_no_top_level("cbor::lazy: the lazy holds no top-level item");
    auto const found =
        detail::read_with_new_budget(top_level.encoded, [this](detail::cursor, detail::budget &work) {
            return finish(read_entries(*this, work));
        });
    if (!found) [[unlikely]]
        return std::unexpected(found.error());
    return lazy_entries(found->source, detail::validity::offset{found->offset}, found->count);
}

inline result<owning<item>> lazy::to_item() const
{
    return result<owning<item>>(to_item_or_error());
}

inline std::expected<owning<item>, error> lazy::to_item_or_error() const
{
    throw_logic_error_if_no_top_level("cbor::lazy::to_item: the lazy holds no top-level item");
    if (typed_array_tag != 0) [[unlikely]] {
        auto const found = resolve_or_error();
        if (!found) [[unlikely]]
            return std::unexpected(found.error());
        std::string encoded;
        detail::heads::append_head(encoded, found->h.major, found->h.info, found->h.argument);
        return detail::decode_tree<false>(encoded);
    }
    if (offset == 0)
        return detail::decode_tree<false>(top_level.encoded);
    auto const item = detail::read_with_new_budget(
        top_level.encoded,
        [this](detail::cursor, detail::budget &work) -> std::expected<std::string_view, error> {
            detail::cursor const after =
                detail::well_formedness::skip_item<true>(read_from(top_level.encoded, offset, work));
            if (!after) [[unlikely]]
                return std::unexpected(after.kind());
            detail::cursor c = read_from(top_level.encoded, offset, work);
            std::size_t const size = c.left() - after.left();
            return std::move(c).take(size).value.text();
        });
    if (!item) [[unlikely]]
        return std::unexpected(item.error());
    return detail::decode_tree<false>(*item);
}

}

#include "query.hpp"
