#pragma once
#include "Fwd.h"

#include <concepts>
#include <string_view>
#include <type_traits>

namespace jspp::concepts {

template <typename T>
concept NumberLike = std::is_arithmetic_v<T>;

template <typename T>
concept StringLike = std::convertible_to<T, std::string_view>;

template <typename T>
concept HasDefaultConstructor = requires { T{}; };

template <typename T>
concept HasEquality = requires(T const& lhs, T const& rhs) {
    { lhs == rhs } -> std::convertible_to<bool>;
};


template <typename T>
concept WrapType = std::derived_from<T, Value>;


template <typename T>
struct HandleTraits {
    using type       = void;
    using value_type = void;

    static constexpr bool is_local  = false;
    static constexpr bool is_global = false;
    static constexpr bool is_weak   = false;
    static constexpr bool is_handle = is_local || is_global || is_weak;
};

template <WrapType T>
struct HandleTraits<Local<T>> : HandleTraits<T> {
    using type       = Local<T>;
    using value_type = T;

    static constexpr bool is_local  = true;
    static constexpr bool is_handle = true;
};
template <WrapType T>
struct HandleTraits<Global<T>> : HandleTraits<T> {
    using type       = Global<T>;
    using value_type = T;

    static constexpr bool is_global = true;
    static constexpr bool is_handle = true;
};
template <WrapType T>
struct HandleTraits<Weak<T>> : HandleTraits<T> {
    using type       = Weak<T>;
    using value_type = T;

    static constexpr bool is_weak   = true;
    static constexpr bool is_handle = true;
};

template <typename T>
inline constexpr bool is_handle_v = HandleTraits<std::remove_cvref_t<T>>::is_handle;

template <typename T>
inline constexpr bool is_local_v = HandleTraits<std::remove_cvref_t<T>>::is_local;

template <typename T>
inline constexpr bool is_global_v = HandleTraits<std::remove_cvref_t<T>>::is_global;

template <typename T>
inline constexpr bool is_weak_v = HandleTraits<std::remove_cvref_t<T>>::is_weak;

/**
 * The jspp value classes: Value subtypes excluding the handle wrappers
 * (Local/Global/Weak). is_handle_v is checked first: its wrapper pattern
 * match never touches derived_from, so class-template partial-specialization
 * ordering stays usable while a wrapper class is still incomplete.
 */
template <typename T>
concept ValueClass = !is_handle_v<T> && std::derived_from<T, Value>;

} // namespace jspp::concepts