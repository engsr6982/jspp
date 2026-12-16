#pragma once
#include "V8Scope.h"

#include "jspp/core/ValueHelper.h"

#include "jspp-backend/traits/TraitReference.h"

namespace jspp::v8_backend {


template <concepts::WrapType T>
Local<T> V8EscapeScope::escape(Local<T> value) {
    auto v8local = ValueHelper::unwrap(value).template As<internal::V8Type_v<T>>();
    return ValueHelper::wrap<T>(handleScope_.Escape(v8local));
}


} // namespace jspp::v8_backend