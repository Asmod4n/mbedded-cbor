/**
 * @file
 * Gives cbor::expected, the value or the error that a read of cbor::schema gives.
 * It is a std::expected that checks each read of its state and gives the members of a named object only.
 */
#pragma once

#include <concepts>
#include <expected>
#include <functional>
#include <type_traits>
#include <utility>

#include "error.hpp"
#include "result.hpp"
#include "validity.hpp"

namespace cbor
{

template <class>
class schema;

template <class>
class static_dictionary;

template <class>
class typed_array_view;

namespace detail
{

class reflection;

}

/**
 * @brief The value of a read, or its error: a `std::expected<T, E>` with checked reads.
 *
 * Only the library makes one; a program copies, moves, compares and reads it. It has the readers of
 * `std::expected`. It is built in the place where the caller holds it, so a read moves no value.
 * Every read checks the state: `*`, `->` and `value()` of an error, and `error()` of a value, throw
 * `std::logic_error`.
 * A temporary gives its value by `*` and `value()` where the value holds nothing that the temporary owns: a
 * number, a `std::string_view`, a `std::string`, a `std::vector<std::byte>` or a `cbor::ref`. Every other read of a
 * temporary, and each monadic form on a temporary, does not compile: `*form::adopt(std::move(bytes))` and
 * `form::adopt(std::move(bytes))->at_path<"$.make">()` are ill-formed. There each step is a named variable, and the
 * next call goes on that variable.
 * No conversion to or from `std::expected` exists.
 *
 * @code{.example}
 * bytes: d8 71 82 9a 00 00 00 15 d8 72 84 64 6d 61 6b 65 65 73 65 61 74 73 65 74 69 72 65 73 65 74 72 61 63 6b d8 72 82 68 64 69 61 6d 65 74 65 72 68 70 72 65 73 73 75 72 65 82 19 07 08 82 82 68 64 69 61 6d 65 74 65 72 18 45 82 68 70 72 65 73 73 75 72 65 18 55 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 f7 d9 07 09 d8 80 9a 00 00 00 04 c6 1a 00 00 00 01 18 05 c6 3a 00 00 00 01 c6 1a 00 00 00 02 5a 00 00 00 10 00 00 00 d3 00 00 00 94 00 00 00 9e 00 00 00 b4 7a 00 00 00 05 56 6f 6c 76 6f d9 80 69 82 e2 5a 00 00 00 0c 11 00 00 00 20 40 12 00 00 00 10 40 d8 56 5a 00 00 00 18 00 00 00 00 00 00 f0 3f 00 00 00 00 00 00 00 40 00 00 00 00 00 00 08 40 c6 00
 * call: auto const root = cbor::schema<car>::adopt(std::move(bytes))
 * result: accessor of a car
 * call: root->at_path<"$.seats">()
 * result: 5
 * @endcode
 *
 * @ingroup errors
 */
template <class T, class E = error>
class [[nodiscard]] expected : std::expected<T, E>
{
    template <class... A>
        requires std::is_constructible_v<std::expected<T, E>, A...>
    constexpr expected(A &&...a) : std::expected<T, E>(std::forward<A>(a)...)
    {
    }

    /**
     * @brief Does not compile: a `std::expected` would move its value into the cbor::expected.
     */
    expected(std::expected<T, E> const &) = delete;
    /**
     * @brief Does not compile: a `std::expected` would move its value into the cbor::expected.
     */
    expected(std::expected<T, E> &&) = delete;

    template <class R>
    static constexpr bool is_expected = false;

    template <class U, class G>
    static constexpr bool is_expected<expected<U, G>> = true;

    template <class, class>
    friend class expected;

    template <class>
    friend class schema;

    template <class>
    friend class static_dictionary;

    template <class>
    friend class typed_array_view;

    friend class detail::reflection;

public:
    using typename std::expected<T, E>::value_type;
    using typename std::expected<T, E>::error_type;
    using std::expected<T, E>::has_value;
    using std::expected<T, E>::operator bool;
    using std::expected<T, E>::value_or;

    constexpr expected(expected const &) = default;
    constexpr expected(expected &&) = default;
    constexpr expected &operator=(expected const &) = default;
    constexpr expected &operator=(expected &&) = default;

    /**
     * @brief Gives the value.
     *
     * @throws std::logic_error the object holds an error
     */
    constexpr T const &operator*() const & CBOR_LIFETIMEBOUND
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: operator* of an error");
        return std::expected<T, E>::operator*();
    }

    constexpr T &operator*() & CBOR_LIFETIMEBOUND
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: operator* of an error");
        return std::expected<T, E>::operator*();
    }

    constexpr T operator*() const &&
        requires detail::value_outlives_result<T>
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: operator* of an error");
        return std::expected<T, E>::operator*();
    }

    constexpr T operator*() &&
        requires detail::value_outlives_result<T>
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: operator* of an error");
        return std::move(std::expected<T, E>::operator*());
    }

    /**
     * @brief Does not compile: a temporary gives its value only where the value holds nothing that the temporary
     * owns.
     */
    T operator*() const &&
        requires(!detail::value_outlives_result<T>)
    = delete;
    /**
     * @brief Does not compile: a temporary gives its value only where the value holds nothing that the temporary
     * owns.
     */
    T operator*() &&
        requires(!detail::value_outlives_result<T>)
    = delete;

    /**
     * @brief Gives the address of the value.
     *
     * @throws std::logic_error the object holds an error
     */
    constexpr T const *operator->() const & CBOR_LIFETIMEBOUND
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: operator-> of an error");
        return std::expected<T, E>::operator->();
    }

    constexpr T *operator->() & CBOR_LIFETIMEBOUND
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: operator-> of an error");
        return std::expected<T, E>::operator->();
    }

    /**
     * @brief Does not compile: `->` gives a pointer into the object, and a temporary ends with its expression.
     */
    T const *operator->() const && = delete;
    /**
     * @brief Does not compile: `->` gives a pointer into the object, and a temporary ends with its expression.
     */
    T *operator->() && = delete;

    /**
     * @brief Gives the value.
     *
     * @throws std::logic_error the object holds an error
     */
    constexpr T const &value() const & CBOR_LIFETIMEBOUND
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: value() of an error");
        return std::expected<T, E>::operator*();
    }

    constexpr T &value() & CBOR_LIFETIMEBOUND
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: value() of an error");
        return std::expected<T, E>::operator*();
    }

    constexpr T value() const &&
        requires detail::value_outlives_result<T>
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: value() of an error");
        return std::expected<T, E>::operator*();
    }

    constexpr T value() &&
        requires detail::value_outlives_result<T>
    {
        detail::validity::throw_logic_error_if(!this->has_value(), "cbor::expected: value() of an error");
        return std::move(std::expected<T, E>::operator*());
    }

    /**
     * @brief Does not compile: `value()` of a temporary gives only a value that holds nothing that the temporary
     * owns.
     */
    T value() const &&
        requires(!detail::value_outlives_result<T>)
    = delete;
    /**
     * @brief Does not compile: `value()` of a temporary gives only a value that holds nothing that the temporary
     * owns.
     */
    T value() &&
        requires(!detail::value_outlives_result<T>)
    = delete;

    /**
     * @brief Gives the error.
     *
     * @throws std::logic_error the object holds a value
     */
    constexpr E const &error() const & CBOR_LIFETIMEBOUND
    {
        detail::validity::throw_logic_error_if(this->has_value(), "cbor::expected: error() of a value");
        return std::expected<T, E>::error();
    }

    /**
     * @brief Does not compile: `error()` gives a reference into the object, and a temporary ends with its
     * expression.
     */
    E const &&error() const && = delete;

    /**
     * @brief Gives the result of `f(value)`, or the error.
     *
     * `f` gives a cbor::expected with the same error type.
     */
    template <class F>
        requires is_expected<std::remove_cvref_t<std::invoke_result_t<F, T const &>>> &&
                 std::is_same_v<typename std::remove_cvref_t<std::invoke_result_t<F, T const &>>::error_type, E>
    constexpr auto and_then(F &&f) const & -> std::remove_cvref_t<std::invoke_result_t<F, T const &>>
    {
        if (this->has_value())
            return std::invoke(std::forward<F>(f), std::expected<T, E>::operator*());
        return std::remove_cvref_t<std::invoke_result_t<F, T const &>>(std::unexpect, std::expected<T, E>::error());
    }

    /**
     * @brief Does not compile: `and_then` reads the value in place, so it takes a named object.
     */
    template <class F>
    auto and_then(F &&) && = delete;
    /**
     * @brief Does not compile: `and_then` reads the value in place, so it takes a named object.
     */
    template <class F>
    auto and_then(F &&) const && = delete;

    /**
     * @brief Gives a cbor::expected that holds `f(value)`, or the error.
     */
    template <class F>
    constexpr auto transform(F &&f) const & -> expected<std::remove_cv_t<std::invoke_result_t<F, T const &>>, E>
    {
        using U = std::remove_cv_t<std::invoke_result_t<F, T const &>>;
        if (!this->has_value())
            return expected<U, E>(std::unexpect, std::expected<T, E>::error());
        return expected<U, E>(std::in_place, std::invoke(std::forward<F>(f), std::expected<T, E>::operator*()));
    }

    /**
     * @brief Does not compile: `transform` reads the value in place, so it takes a named object.
     */
    template <class F>
    auto transform(F &&) && = delete;
    /**
     * @brief Does not compile: `transform` reads the value in place, so it takes a named object.
     */
    template <class F>
    auto transform(F &&) const && = delete;

    /**
     * @brief Gives a copy of the value, or the result of `f(error)`.
     *
     * `f` gives a cbor::expected with the same value type.
     */
    template <class F>
        requires is_expected<std::remove_cvref_t<std::invoke_result_t<F, E const &>>> &&
                 std::is_same_v<typename std::remove_cvref_t<std::invoke_result_t<F, E const &>>::value_type, T>
    constexpr auto or_else(F &&f) const & -> std::remove_cvref_t<std::invoke_result_t<F, E const &>>
    {
        if (this->has_value())
            return expected(std::in_place, std::expected<T, E>::operator*());
        return std::invoke(std::forward<F>(f), std::expected<T, E>::error());
    }

    /**
     * @brief Does not compile: `or_else` reads the error in place, so it takes a named object.
     */
    template <class F>
    auto or_else(F &&) && = delete;
    /**
     * @brief Does not compile: `or_else` reads the error in place, so it takes a named object.
     */
    template <class F>
    auto or_else(F &&) const && = delete;

    /**
     * @brief Gives a copy of the value, or a cbor::expected that holds `f(error)`.
     */
    template <class F>
    constexpr auto transform_error(F &&f) const & -> expected<T, std::remove_cv_t<std::invoke_result_t<F, E const &>>>
    {
        using G = std::remove_cv_t<std::invoke_result_t<F, E const &>>;
        if (this->has_value())
            return expected<T, G>(std::in_place, std::expected<T, E>::operator*());
        return expected<T, G>(std::unexpect, std::invoke(std::forward<F>(f), std::expected<T, E>::error()));
    }

    /**
     * @brief Does not compile: `transform_error` reads the error in place, so it takes a named object.
     */
    template <class F>
    auto transform_error(F &&) && = delete;
    /**
     * @brief Does not compile: `transform_error` reads the error in place, so it takes a named object.
     */
    template <class F>
    auto transform_error(F &&) const && = delete;

    /**
     * @brief Compares as two `std::expected` compare.
     */
    template <class U, class G>
    friend constexpr bool operator==(expected const &a, expected<U, G> const &b)
    {
        return static_cast<std::expected<T, E> const &>(a) == static_cast<std::expected<U, G> const &>(b);
    }

    /**
     * @brief Gives `true` when `a` holds a value equal to `v`.
     */
    template <class U>
        requires(!is_expected<U>)
    friend constexpr bool operator==(expected const &a, U const &v)
    {
        return static_cast<std::expected<T, E> const &>(a) == v;
    }

    /**
     * @brief Gives `true` when `a` holds an error equal to `e.error()`.
     */
    template <class G>
    friend constexpr bool operator==(expected const &a, std::unexpected<G> const &e)
    {
        return static_cast<std::expected<T, E> const &>(a) == e;
    }
};

}
