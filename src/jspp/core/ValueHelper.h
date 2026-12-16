#pragma once
#include "Concepts.h"

#include "jspp-backend/traits/TraitReference.h"


namespace jspp {

struct ValueHelper {
    ValueHelper() = delete;

    /**
     * @brief Extract the untyped backend raw handle of a typed handle.
     * @note  The storage view is backend-uniform (QJS: JSValue, V8:
     *        v8::Local<v8::Value>); call sites that feed a specific engine API
     *        recover the concrete view with an explicit As cast.
     */
    template <concepts::WrapType T>
    [[nodiscard]] inline static auto unwrap(Local<T> const& value) {
        return value.val_.impl_;
    }

    /** Wrap a backend raw handle into a typed handle. Adopting, not duplicating. */
    template <concepts::WrapType T>
    [[nodiscard]] inline static Local<T> wrap(typename internal::ImplType<T>::type raw) {
        return Local<T>{raw};
    }
};


} // namespace jspp
