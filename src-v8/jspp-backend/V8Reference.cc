#include "V8Helper.h"
#include "jspp/core/EngineScope.h"
#include "jspp/core/Exception.h"
#include "jspp/core/Reference.h"
#include "jspp/core/Value.h"
#include "jspp/core/ValueHelper.h"
#include "v8-object.h"

#include "V8Reference.inl"

JSPP_WARNING_GUARD_BEGIN
#include <v8-exception.h>
#include <v8-local-handle.h>
#include <v8-primitive.h>
#include <v8-promise.h>
#include <v8-proxy.h>
#include <v8-value.h>
JSPP_WARNING_GUARD_END

namespace jspp {

// Value lifecycle
Value::Value(BackendImpl raw) noexcept : impl_{raw} {}
Value::~Value()                           = default;
Value::Value(Value const&)                = default;
Value::Value(Value&&) noexcept            = default;
Value& Value::operator=(Value const&)     = default;
Value& Value::operator=(Value&&) noexcept = default;


bool Value::isNull() const { return !impl_.IsEmpty() && impl_->IsNull(); }
bool Value::isUndefined() const { return !impl_.IsEmpty() && impl_->IsUndefined(); }
bool Value::isNullOrUndefined() const { return !impl_.IsEmpty() && impl_->IsNullOrUndefined(); }
bool Value::isBoolean() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsBoolean(); }
bool Value::isNumber() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsNumber(); }
bool Value::isBigInt() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsBigInt(); }
bool Value::isString() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsString(); }
bool Value::isSymbol() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsSymbol(); }
bool Value::isObject() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsObject(); }
bool Value::isArray() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsArray(); }
bool Value::isFunction() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsFunction(); }
bool Value::isPromise() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsPromise(); }
bool Value::isProxy() const { return !impl_.IsEmpty() && !isNullOrUndefined() && impl_->IsProxy(); }


Local<Value> Value::asValue() const { return ValueHelper::wrap<Value>(impl_); }
Local<Null>  Value::asNull() const {
    if (isNull()) return ValueHelper::wrap<Null>(impl_.As<v8::Primitive>());
    throw Exception("cannot convert to Null");
}
Local<Undefined> Value::asUndefined() const {
    if (isUndefined()) return ValueHelper::wrap<Undefined>(impl_.As<v8::Primitive>());
    throw Exception("cannot convert to Undefined");
}
Local<Boolean> Value::asBoolean() const {
    if (isBoolean()) return ValueHelper::wrap<Boolean>(impl_.As<v8::Boolean>());
    throw Exception("cannot convert to Boolean");
}
Local<Number> Value::asNumber() const {
    if (isNumber()) return ValueHelper::wrap<Number>(impl_.As<v8::Number>());
    throw Exception("cannot convert to Number");
}
Local<BigInt> Value::asBigInt() const {
    if (isBigInt()) return ValueHelper::wrap<BigInt>(impl_.As<v8::BigInt>());
    throw Exception("cannot convert to BigInt");
}
Local<String> Value::asString() const {
    if (isString()) return ValueHelper::wrap<String>(impl_.As<v8::String>());
    throw Exception("cannot convert to String");
}
Local<Symbol> Value::asSymbol() const {
    if (isSymbol()) return ValueHelper::wrap<Symbol>(impl_.As<v8::Symbol>());
    throw Exception("cannot convert to Symbol");
}
Local<Object> Value::asObject() const {
    if (isObject()) return ValueHelper::wrap<Object>(impl_.As<v8::Object>());
    throw Exception("cannot convert to Object");
}
Local<Array> Value::asArray() const {
    if (isArray()) return ValueHelper::wrap<Array>(impl_.As<v8::Array>());
    throw Exception("cannot convert to Array");
}
Local<Function> Value::asFunction() const {
    if (isFunction()) return ValueHelper::wrap<Function>(impl_.As<v8::Function>());
    throw Exception("cannot convert to Function");
}
Local<Promise> Value::asPromise() const {
    if (isPromise()) return ValueHelper::wrap<Promise>(impl_.As<v8::Promise>());
    throw Exception("cannot convert to Promise");
}
Local<Proxy> Value::asProxy() const {
    if (isProxy()) return ValueHelper::wrap<Proxy>(impl_.As<v8::Proxy>());
    throw Exception("cannot convert to Proxy");
}

Local<String> Value::toString() {
    if (isNull()) return String::newString("null");
    if (isUndefined()) return String::newString("undefined");
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         maybe = impl_->ToString(ctx);
    /* TODO: Add MaybeLocal Check */
    return ValueHelper::wrap<String>(maybe.ToLocalChecked());
}

void Value::reset() { impl_.Clear(); }

bool Value::strictlyEquals(Value const& other) const { return impl_->StrictEquals(other.impl_); }


bool     Boolean::getValue() const { return impl_.As<v8::Boolean>()->Value(); }
Boolean::operator bool() const { return impl_.As<v8::Boolean>()->Value(); }


int    Number::getInt32() const { return static_cast<int>(impl_.As<v8::Number>()->Value()); }
float  Number::getFloat() const { return static_cast<float>(impl_.As<v8::Number>()->Value()); }
double Number::getDouble() const { return impl_.As<v8::Number>()->Value(); }


int64_t BigInt::getInt64() const {
    bool lossless = false;
    auto v        = impl_.As<v8::BigInt>()->Int64Value(&lossless);
    if (!lossless) {
        throw Exception("BigInt value is out of int64 range", ExceptionType::TypeError);
    }
    return v;
}
uint64_t BigInt::getUint64() const {
    bool lossless = false;
    auto v        = impl_.As<v8::BigInt>()->Uint64Value(&lossless);
    if (!lossless) {
        throw Exception("BigInt value is out of uint64 range (or negative)", ExceptionType::TypeError);
    }
    return v;
}


int         String::length() const { return impl_.As<v8::String>()->Length(); }
std::string String::getValue() const {
    auto                  isolate = v8_backend::V8Helper::currentIsolateChecked();
    v8::String::Utf8Value utf8(isolate, impl_);
    if (*utf8 == nullptr) {
        throw Exception("Cannot convert v8::String to std::string");
    }
    return std::string{*utf8, static_cast<size_t>(utf8.length())};
}


Local<Value> Symbol::getDescription() {
    auto isolate = v8_backend::V8Helper::currentIsolateChecked();
    auto maybe   = impl_.As<v8::Symbol>()->Description(isolate);
    return ValueHelper::wrap<Value>(maybe);
}


bool Object::has(Local<String> const& key) const {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         maybe = impl_.As<v8::Object>()->Has(ctx, ValueHelper::unwrap(key));
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // trap exception, not a falsy result
    }
    return maybe.FromJust();
}

Local<Value> Object::get(Local<String> const& key) const {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         maybe = impl_.As<v8::Object>()->Get(ctx, ValueHelper::unwrap(key));
    v8_backend::V8Helper::rethrowException(vtry);
    return ValueHelper::wrap<Value>(maybe.ToLocalChecked());
}

void Object::set(Local<String> const& key, Local<Value> const& value) {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         maybe = impl_.As<v8::Object>()->Set(ctx, ValueHelper::unwrap(key), ValueHelper::unwrap(value));
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // trap exception, not a failed write
    }
}

void Object::remove(Local<String> const& key) {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         maybe = impl_.As<v8::Object>()->Delete(ctx, ValueHelper::unwrap(key));
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // trap exception, not a failed delete
    }
}

std::vector<Local<String>> Object::getOwnPropertyNames() const {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};

    auto maybe = impl_.As<v8::Object>()->GetOwnPropertyNames(ctx);
    v8_backend::V8Helper::rethrowException(vtry);
    auto array = maybe.ToLocalChecked();

    std::vector<Local<String>> result;
    result.reserve(array->Length());

    auto& engine = EngineScope::currentEngineChecked();
    for (uint32_t i = 0; i < array->Length(); ++i) {
        StackFrameScope frame{engine};

        auto maybeVal = array->Get(ctx, i);
        v8_backend::V8Helper::rethrowException(vtry);
        auto value = maybeVal.ToLocalChecked();
        if (value->IsString()) {
            result.push_back(frame.escape(ValueHelper::wrap<String>(value.As<v8::String>())));
        }
    }
    return result;
}

bool Object::instanceof(Local<Value> const& type) const {
    if (!type->isObject()) {
        return false;
    }
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};

    auto maybe = impl_.As<v8::Object>()->InstanceOf(ctx, ValueHelper::unwrap(type->asObject()).As<v8::Object>());
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // instanceof trap exception
    }
    return maybe.FromJust();
}

bool Object::defineOwnProperty(Local<String> const& key, Local<Value> const& value, PropertyAttribute attrs) const {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};

    auto maybe = impl_.As<v8::Object>()->DefineOwnProperty(
        ctx,
        ValueHelper::unwrap(key).As<v8::Name>(),
        ValueHelper::unwrap(value),
        v8_backend::V8Helper::castAttribute(attrs)
    );
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // trap exception, not a rejected definition
    }
    return maybe.FromJust();
}

// todo: wait PropertyDescriptor implementation
// bool Object::defineProperty(Local<String> const& key, PropertyDescriptor& desc) const {
//     auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
//     v8::TryCatch vtry{isolate};
//     auto maybe = impl_.As<v8::Object>()->DefineProperty(ctx, key, desc);
//     v8_backend::V8Helper::rethrowException(vtry);
//     return maybe.ToChecked();
// }


size_t Array::length() const { return static_cast<size_t>(impl_.As<v8::Array>()->Length()); }

Local<Value> Array::get(size_t index) const {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         maybe = impl_.As<v8::Array>()->Get(ctx, static_cast<uint32_t>(index));
    v8_backend::V8Helper::rethrowException(vtry);
    return ValueHelper::wrap<Value>(maybe.ToLocalChecked());
}

void Array::set(size_t index, Local<Value> const& value) {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         maybe = impl_.As<v8::Array>()->Set(ctx, static_cast<uint32_t>(index), ValueHelper::unwrap(value));
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // trap exception, not a failed write
    }
}

void Array::push(Local<Value> const& value) {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};
    auto         arr   = impl_.As<v8::Array>();
    auto         maybe = arr->Set(ctx, arr->Length(), ValueHelper::unwrap(value));
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // trap exception, not a failed write
    }
}

void Array::clear() {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};

    // Method 1: Set length = 0
    auto len_str = v8::String::NewFromUtf8Literal(isolate, "length");
    auto maybe   = impl_.As<v8::Array>()->Set(ctx, len_str, v8::Integer::New(isolate, 0));
    if (maybe.IsNothing()) {
        v8_backend::V8Helper::rethrowException(vtry); // trap exception, not a failed write
    }
}


bool Function::isAsyncFunction() const { return impl_.As<v8::Function>()->IsAsyncFunction(); }

bool Function::isConstructor() const { return impl_.As<v8::Function>()->IsConstructor(); }

Local<Value> Function::call(Local<Value> const& thiz, std::span<const Local<Value>> args) const {
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};

    int argc = static_cast<int>(args.size());

    v8::Local<v8::Value>* argv = nullptr;
    if (!args.empty()) {
        static_assert(
            sizeof(Local<Value>) == sizeof(v8::Local<v8::Value>),
            "Local<Value> must be binary-compatible with v8::Local<v8::Value>"
        );
        argv = reinterpret_cast<v8::Local<v8::Value>*>(const_cast<Local<Value>*>(args.data()));
    }

    auto result = impl_.As<v8::Function>()->Call(ctx, ValueHelper::unwrap(thiz), argc, argv);
    v8_backend::V8Helper::rethrowException(vtry);
    return ValueHelper::wrap<Value>(result.ToLocalChecked());
}

Local<Value> Function::callAsConstructor(std::span<const Local<Value>> args) const {
    if (!isConstructor()) {
        throw std::logic_error("Function::callAsConstructor called on non-constructor");
    }
    auto&& [isolate, ctx] = v8_backend::V8Helper::currentIsolateContextChecked();
    v8::TryCatch vtry{isolate};

    int argc = static_cast<int>(args.size());

    v8::Local<v8::Value>* argv = nullptr;
    if (!args.empty()) {
        static_assert(
            sizeof(Local<Value>) == sizeof(v8::Local<v8::Value>),
            "Local<Value> must be binary-compatible with v8::Local<v8::Value>"
        );
        argv = reinterpret_cast<v8::Local<v8::Value>*>(const_cast<Local<Value>*>(args.data()));
    }

    auto result = impl_.As<v8::Function>()->CallAsConstructor(ctx, argc, argv);
    v8_backend::V8Helper::rethrowException(vtry);
    return ValueHelper::wrap<Value>(result.ToLocalChecked());
}


// Display and instantiate all handles to avoid undefined symbols
//  caused by some handles not being instantiated
namespace v8_backend {
#define EXPLICIT_INSTANTIATE_BACKEND(T) template struct V8GlobalRef<T>;

EXPLICIT_INSTANTIATE_BACKEND(Value)
EXPLICIT_INSTANTIATE_BACKEND(Null)
EXPLICIT_INSTANTIATE_BACKEND(Undefined)
EXPLICIT_INSTANTIATE_BACKEND(Boolean)
EXPLICIT_INSTANTIATE_BACKEND(Number)
EXPLICIT_INSTANTIATE_BACKEND(BigInt)
EXPLICIT_INSTANTIATE_BACKEND(String)
EXPLICIT_INSTANTIATE_BACKEND(Symbol)
EXPLICIT_INSTANTIATE_BACKEND(Object)
EXPLICIT_INSTANTIATE_BACKEND(Array)
EXPLICIT_INSTANTIATE_BACKEND(Function)
EXPLICIT_INSTANTIATE_BACKEND(Promise)
EXPLICIT_INSTANTIATE_BACKEND(Proxy)
#undef EXPLICIT_INSTANTIATE_BACKEND
} // namespace v8_backend

#define EXPLICIT_INSTANTIATE_REF(T)                                                                                    \
    template class Global<T>;                                                                                          \
    template class Weak<T>;

EXPLICIT_INSTANTIATE_REF(Value)
EXPLICIT_INSTANTIATE_REF(Null)
EXPLICIT_INSTANTIATE_REF(Undefined)
EXPLICIT_INSTANTIATE_REF(Boolean)
EXPLICIT_INSTANTIATE_REF(Number)
EXPLICIT_INSTANTIATE_REF(BigInt)
EXPLICIT_INSTANTIATE_REF(String)
EXPLICIT_INSTANTIATE_REF(Symbol)
EXPLICIT_INSTANTIATE_REF(Object)
EXPLICIT_INSTANTIATE_REF(Array)
EXPLICIT_INSTANTIATE_REF(Function)
EXPLICIT_INSTANTIATE_REF(Promise)
EXPLICIT_INSTANTIATE_REF(Proxy)
#undef EXPLICIT_INSTANTIATE_REF

} // namespace jspp
