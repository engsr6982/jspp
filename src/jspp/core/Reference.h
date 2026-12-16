#pragma once
#include "Concepts.h" // NOLINT
#include "Fwd.h"
#include "jspp/Macro.h"

#include <concepts>
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "jspp-backend/traits/TraitEngine.h"
#include "jspp-backend/traits/TraitReference.h"

#include "jspp/core/Value.h"
#include "jspp/core/ValueHelper.h"

namespace jspp {

/**
 * @brief Typed handle owning a Value-derived object by value.
 * @tparam T Value-derived handle class. Its API is reached through
 *         operator->, which follows the Value inheritance chain
 *         (Function -> Object -> Value), mirroring the engine-native shape.
 * @note  Handles are copyable; copying duplicates the backend reference where
 *        the backend requires it. The raw backend handle never leaves the
 *        Value object: ValueHelper::wrap/unwrap is the only gateway, and the
 *        Value classes keep their raw-handle constructors protected.
 */
template <typename T>
class Local {
public:
    JSPP_DISABLE_NEW();
    Local() noexcept                   = default; // empty handle; meaningful only for T = Value
    Local(Local const&)                = default;
    Local(Local&&) noexcept            = default;
    Local& operator=(Local const&)     = default;
    Local& operator=(Local&&) noexcept = default;
    ~Local()                           = default;

    /** Upcast toward the hierarchy root; the backend handle is shared, not duplicated. */
    template <concepts::WrapType U>
        requires std::derived_from<U, T>
    Local(Local<U> const& other) : val_(other.val_) {}

    bool operator==(Local<Value> const& other) const { return val_.strictlyEquals(other.val_); }

    [[nodiscard]] T* operator->() const { return std::addressof(val_); }

    [[nodiscard]] T& operator*() const { return val_; }

private:
    /** Internal: adopt a backend raw handle. ValueHelper::wrap is the gateway. */
    explicit Local(typename internal::ImplType<T>::type raw) : val_(raw) {}

    mutable T val_;

    template <typename>
    friend class Local;
    friend struct ValueHelper;
};

template <typename T>
class Global final {
    static_assert(std::is_base_of_v<Value, T>, "T must be derived from Value");

    using BackendImpl = internal::ImplType<Global<T>>::type;
    BackendImpl impl;

    friend Engine;
    friend Weak<T>;
    friend internal::ImplType<Engine>::type;

public:
    JSPP_DISABLE_COPY(Global);

    Global() noexcept; // empty

    explicit Global(Local<T> const& val);
    explicit Global(Weak<T>&& val);

    Global(Global<T>&& other) noexcept;
    Global& operator=(Global<T>&& other) noexcept;

    ~Global();

    [[nodiscard]] Local<T> get() const;

    [[nodiscard]] Local<Value> getValue() const;

    [[nodiscard]] bool isEmpty() const;

    void reset();

    void reset(Local<T> const& val);

    [[nodiscard]] Engine* engine() const;
};

template <typename T>
class Weak final {
    static_assert(std::is_base_of_v<Value, T>, "T must be derived from Value");

    using BackendImpl = internal::ImplType<Weak<T>>::type;
    BackendImpl impl;

    friend Engine;
    friend Global<T>;
    friend internal::ImplType<Engine>::type;

public:
    JSPP_DISABLE_COPY(Weak);

    Weak() noexcept; // empty

    explicit Weak(Local<T> const& val);
    explicit Weak(Global<T>&& val);

    Weak(Weak<T>&& other) noexcept;
    Weak& operator=(Weak<T>&& other) noexcept;

    ~Weak();

    [[nodiscard]] Local<T> get() const;

    [[nodiscard]] Local<Value> getValue() const;

    [[nodiscard]] bool isEmpty() const;

    void reset();

    void reset(Local<T> const& val);

    [[nodiscard]] Engine* engine() const;
};


} // namespace jspp

#include "Reference.inl" // NOLINT
