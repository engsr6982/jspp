#include "QjsHelper.h"
#include "jspp/core/EngineScope.h"
#include "jspp/core/Exception.h"
#include "jspp/core/Reference.h"
#include "jspp/core/Value.h"
#include "jspp/core/ValueHelper.h"

#include "QjsReference.inl"
#include "quickjs.h"


namespace jspp {

// Value lifecycle
Value::Value(BackendImpl raw) noexcept : impl_{raw} {}

Value::~Value() { qjs_backend::QjsHelper::freeValue(impl_); }

Value::Value(Value const& cp) : impl_{cp.impl_} { qjs_backend::QjsHelper::dupValue(impl_); }

Value::Value(Value&& mv) noexcept : impl_{mv.impl_} { mv.impl_ = JS_UNDEFINED; }

Value& Value::operator=(Value const& cp) {
    if (this != &cp) {
        JSValue new_val = qjs_backend::QjsHelper::dupValue(cp.impl_);
        qjs_backend::QjsHelper::freeValue(impl_);
        impl_ = new_val;
    }
    return *this;
}

Value& Value::operator=(Value&& mv) noexcept {
    if (this != &mv) {
        qjs_backend::QjsHelper::freeValue(impl_);
        impl_    = mv.impl_;
        mv.impl_ = JS_UNDEFINED;
    }
    return *this;
}


bool Value::isNull() const { return !JS_IsUninitialized(impl_) && JS_IsNull(impl_); }
bool Value::isUndefined() const { return !JS_IsUninitialized(impl_) && JS_IsUndefined(impl_); }
bool Value::isNullOrUndefined() const {
    return !JS_IsUninitialized(impl_) && (JS_IsNull(impl_) || JS_IsUndefined(impl_));
}
bool Value::isBoolean() const { return !JS_IsUninitialized(impl_) && JS_IsBool(impl_); }
bool Value::isNumber() const { return !JS_IsUninitialized(impl_) && JS_IsNumber(impl_); }
bool Value::isBigInt() const { return !JS_IsUninitialized(impl_) && JS_IsBigInt(impl_); }
bool Value::isString() const { return !JS_IsUninitialized(impl_) && JS_IsString(impl_); }
bool Value::isSymbol() const { return !JS_IsUninitialized(impl_) && JS_IsSymbol(impl_); }
bool Value::isObject() const { return !JS_IsUninitialized(impl_) && JS_IsObject(impl_); }
bool Value::isArray() const { return !JS_IsUninitialized(impl_) && JS_IsArray(impl_); }
bool Value::isFunction() const {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    return !JS_IsUninitialized(impl_) && JS_IsFunction(ctx, impl_);
}
bool Value::isPromise() const { return !JS_IsUninitialized(impl_) && JS_IsPromise(impl_); }
bool Value::isProxy() const { return !JS_IsUninitialized(impl_) && JS_IsProxy(impl_); }


Local<Value> Value::asValue() const { return ValueHelper::wrap<Value>(qjs_backend::QjsHelper::dupValue(impl_)); }
Local<Null>  Value::asNull() const {
    if (isNull()) return ValueHelper::wrap<Null>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Null");
}
Local<Undefined> Value::asUndefined() const {
    if (isUndefined()) return ValueHelper::wrap<Undefined>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Undefined");
}
Local<Boolean> Value::asBoolean() const {
    if (isBoolean()) return ValueHelper::wrap<Boolean>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Boolean");
}
Local<Number> Value::asNumber() const {
    if (isNumber()) return ValueHelper::wrap<Number>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Number");
}
Local<BigInt> Value::asBigInt() const {
    if (isBigInt()) return ValueHelper::wrap<BigInt>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to BigInt");
}
Local<String> Value::asString() const {
    if (isString()) return ValueHelper::wrap<String>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to String");
}
Local<Symbol> Value::asSymbol() const {
    if (isSymbol()) return ValueHelper::wrap<Symbol>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Symbol");
}
Local<Object> Value::asObject() const {
    if (isObject()) return ValueHelper::wrap<Object>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Object");
}
Local<Array> Value::asArray() const {
    if (isArray()) return ValueHelper::wrap<Array>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Array");
}
Local<Function> Value::asFunction() const {
    if (isFunction()) return ValueHelper::wrap<Function>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Function");
}
Local<Promise> Value::asPromise() const {
    if (isPromise()) return ValueHelper::wrap<Promise>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Promise");
}
Local<Proxy> Value::asProxy() const {
    if (isProxy()) return ValueHelper::wrap<Proxy>(qjs_backend::QjsHelper::dupValue(impl_));
    throw Exception("cannot convert to Proxy");
}

Local<String> Value::toString() {
    if (isNull()) return String::newString("null");
    if (isUndefined()) return String::newString("undefined");
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    auto str = JS_ToString(ctx, impl_);
    qjs_backend::QjsHelper::rethrowException(str);
    return ValueHelper::wrap<String>(str);
}

void Value::reset() {
    if (!JS_IsUninitialized(impl_)) {
        qjs_backend::QjsHelper::freeValue(impl_);
        impl_ = JS_UNDEFINED;
    }
}

bool Value::strictlyEquals(Value const& other) const {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    return JS_IsStrictEqual(ctx, impl_, other.impl_);
}


bool Boolean::getValue() const {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    return JS_ToBool(ctx, impl_);
}
Boolean::operator bool() const { return getValue(); }


int Number::getInt32() const {
    auto ctx    = qjs_backend::QjsHelper::currentContextChecked();
    int  result = 0;
    int  code   = JS_ToInt32(ctx, &result, impl_);
    qjs_backend::QjsHelper::rethrowException(code);
    return result;
}
float  Number::getFloat() const { return static_cast<float>(getDouble()); }
double Number::getDouble() const {
    auto   ctx    = qjs_backend::QjsHelper::currentContextChecked();
    double result = 0;
    int    code   = JS_ToFloat64(ctx, &result, impl_);
    qjs_backend::QjsHelper::rethrowException(code);
    return result;
}


int64_t BigInt::getInt64() const {
    auto    ctx    = qjs_backend::QjsHelper::currentContextChecked();
    int64_t result = 0;
    qjs_backend::QjsHelper::rethrowException(JS_ToBigInt64(ctx, &result, impl_));

    // quickjs 的转换会按位回绕, 用一次往返比较判断是否无损
    auto back     = JS_NewBigInt64(ctx, result);
    bool lossless = JS_IsStrictEqual(ctx, impl_, back);
    JS_FreeValue(ctx, back);
    if (!lossless) {
        throw Exception("BigInt value is out of int64 range", ExceptionType::TypeError);
    }
    return result;
}
uint64_t BigInt::getUint64() const {
    auto     ctx    = qjs_backend::QjsHelper::currentContextChecked();
    uint64_t result = 0;
    qjs_backend::QjsHelper::rethrowException(JS_ToBigUint64(ctx, &result, impl_));

    auto back     = JS_NewBigUint64(ctx, result);
    bool lossless = JS_IsStrictEqual(ctx, impl_, back);
    JS_FreeValue(ctx, back);
    if (!lossless) {
        throw Exception("BigInt value is out of uint64 range (or negative)", ExceptionType::TypeError);
    }
    return result;
}


int String::length() const {
    auto    ctx = qjs_backend::QjsHelper::currentContextChecked();
    int64_t len;
    int     code = JS_GetLength(ctx, impl_, &len);
    qjs_backend::QjsHelper::rethrowException(code);
    return static_cast<int>(len);
}
std::string String::getValue() const {
    auto   ctx = qjs_backend::QjsHelper::currentContextChecked();
    size_t len{};
    auto   cstr = JS_ToCStringLen(ctx, &len, impl_);
    if (cstr == nullptr) [[unlikely]] {
        throw Exception{"Failed to convert String to std::string", ExceptionType::Error};
    }
    std::string copy{cstr, len};
    JS_FreeCString(ctx, cstr);
    return copy;
}


Local<Value> Symbol::getDescription() {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    // TODO: Optimize the implementation of this function
    // tigger Symbol.prototype.description getter
    auto desc = JS_GetPropertyStr(ctx, impl_, "description");
    // Symbol() -> JS_UNDEFINED
    // Symbol('foo') -> JS_TAG_STRING
    return ValueHelper::wrap<Value>(desc);
}


bool Object::has(Local<String> const& key) const {
    auto ctx  = qjs_backend::QjsHelper::currentContextChecked();
    auto atom = JS_ValueToAtom(ctx, ValueHelper::unwrap(key));

    auto ret = JS_HasProperty(ctx, impl_, atom);
    JS_FreeAtom(ctx, atom);

    qjs_backend::QjsHelper::rethrowException(ret);
    return ret != 0;
}

Local<Value> Object::get(Local<String> const& key) const {
    auto ctx  = qjs_backend::QjsHelper::currentContextChecked();
    auto atom = JS_ValueToAtom(ctx, ValueHelper::unwrap(key));

    auto ret = JS_GetProperty(ctx, impl_, atom);
    JS_FreeAtom(ctx, atom);

    qjs_backend::QjsHelper::rethrowException(ret);
    return ValueHelper::wrap<Value>(ret);
}

void Object::set(Local<String> const& key, Local<Value> const& value) {
    auto ctx  = qjs_backend::QjsHelper::currentContextChecked();
    auto atom = JS_ValueToAtom(ctx, ValueHelper::unwrap(key));
    auto ret  = JS_SetProperty(ctx, impl_, atom, qjs_backend::QjsHelper::getDupLocal(value, ctx));
    JS_FreeAtom(ctx, atom);

    qjs_backend::QjsHelper::rethrowException(ret);
}

void Object::remove(Local<String> const& key) {
    auto ctx  = qjs_backend::QjsHelper::currentContextChecked();
    auto atom = JS_ValueToAtom(ctx, ValueHelper::unwrap(key));
    auto ret  = JS_DeleteProperty(ctx, impl_, atom, 0);
    JS_FreeAtom(ctx, atom);
    qjs_backend::QjsHelper::rethrowException(ret);
}

std::vector<Local<String>> Object::getOwnPropertyNames() const {
    auto            ctx  = qjs_backend::QjsHelper::currentContextChecked();
    JSPropertyEnum* ptab = nullptr;
    uint32_t        len  = 0;

    qjs_backend::QjsHelper::rethrowException(
        JS_GetOwnPropertyNames(ctx, &ptab, &len, impl_, JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK | JS_GPN_PRIVATE_MASK)
    );

    std::unique_ptr<JSPropertyEnum, std::function<void(JSPropertyEnum*)>> ptr(ptab, [ctx](JSPropertyEnum* list) {
        if (list) js_free(ctx, list);
    });

    std::vector<Local<String>> ret;
    ret.reserve(len);
    for (uint32_t i = 0; i < len; ++i) {
        ret.push_back(ValueHelper::wrap<String>(JS_AtomToString(ctx, ptab[i].atom)));
        JS_FreeAtom(ctx, ptab[i].atom);
    }
    return ret;
}

bool Object::instanceof(Local<Value> const& type) const {
    if (!type->isObject()) {
        return false;
    }
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    auto ret = JS_IsInstanceOf(ctx, impl_, ValueHelper::unwrap(type));
    qjs_backend::QjsHelper::rethrowException(ret);
    return ret != 0;
}

bool Object::defineOwnProperty(Local<String> const& key, Local<Value> const& value, PropertyAttribute attrs) const {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();

    auto atom = JS_ValueToAtom(ctx, ValueHelper::unwrap(key));

    int ret = JS_DefinePropertyValue(
        ctx,
        impl_,
        atom,
        qjs_backend::QjsHelper::getDupLocal(value, ctx),
        qjs_backend::QjsHelper::castAttribute(attrs)
    );
    JS_FreeAtom(ctx, atom);
    qjs_backend::QjsHelper::rethrowException(ret);
    return ret != 0;
}

// todo: wait PropertyDescriptor implementation
// bool Object::defineProperty(Local<String> const& key, PropertyDescriptor& desc) const {
//     // TODO: implement
//     return false;
// }


size_t Array::length() const {
    auto    ctx = qjs_backend::QjsHelper::currentContextChecked();
    int64_t len;
    int     code = JS_GetLength(ctx, impl_, &len);
    qjs_backend::QjsHelper::rethrowException(code);
    return static_cast<int>(len);
}

Local<Value> Array::get(size_t index) const {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    auto ret = JS_GetPropertyUint32(ctx, impl_, static_cast<uint32_t>(index));
    qjs_backend::QjsHelper::rethrowException(ret);
    return ValueHelper::wrap<Value>(ret);
}

void Array::set(size_t index, Local<Value> const& value) {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    int  code =
        JS_SetPropertyInt64(ctx, impl_, static_cast<int64_t>(index), qjs_backend::QjsHelper::getDupLocal(value, ctx));
    qjs_backend::QjsHelper::rethrowException(code);
}

void Array::push(Local<Value> const& value) { set(length(), value); }

void Array::clear() {
    auto ctx  = qjs_backend::QjsHelper::currentContextChecked();
    int  code = JS_SetLength(ctx, impl_, 0);
    qjs_backend::QjsHelper::rethrowException(code);
}


bool Function::isAsyncFunction() const {
    // In QuickJs, there is no native interface to determine asynchronous functions.
    // Asynchronous functions have their own ClassID and Atom (AsyncFunction).
    // However, QuickJs does not expose this ClassID.

#if QJS_VERSION_MAJOR > 0 || (QJS_VERSION_MAJOR == 0 && QJS_VERSION_MINOR >= 14)
    // O(1) fast path
    return JS_IsAsyncFunction(impl_);
#else
    // fallback
    // TODO: PR #1446 has been merged into QuickJs-NG v0.14.0, removing this fallback code
    // https://github.com/quickjs-ng/quickjs/pull/1446
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    auto rt  = JS_GetRuntime(ctx);

    JSClassID classId = JS_GetClassID(impl_);
    if (classId == 0) {
        return false; // not a object
    }

    JSAtom classNameAtom = JS_GetClassName(rt, classId);
    if (classNameAtom == JS_ATOM_NULL) {
        return false;
    }

    JSAtom targetAtom = JS_NewAtom(ctx, "AsyncFunction");

    bool isAsync = (classNameAtom == targetAtom);

    JS_FreeAtom(ctx, targetAtom);
    JS_FreeAtom(ctx, classNameAtom);
    return isAsync;
#endif
}

bool Function::isConstructor() const {
    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    return JS_IsConstructor(ctx, impl_);
}

Local<Value> Function::call(Local<Value> const& thiz, std::span<const Local<Value>> args) const {
    static_assert(sizeof(Local<Value>) == sizeof(JSValue), "Local<Value> and JSValue must have the same size");

    int  argc = static_cast<int>(args.size());
    auto argv = reinterpret_cast<JSValueConst*>(const_cast<Local<Value>*>(args.data()));

    auto ctx = qjs_backend::QjsHelper::currentContextChecked();

    auto ret = JS_Call(ctx, impl_, qjs_backend::QjsHelper::peekValue(thiz), argc, argv);
    qjs_backend::QjsHelper::rethrowException(ret);
    EngineScope::currentEngineChecked().pumpPendingJobs();
    return ValueHelper::wrap<Value>(ret);
}

Local<Value> Function::callAsConstructor(std::span<const Local<Value>> args) const {
    if (!isConstructor()) {
        throw std::logic_error("Function::callAsConstructor called on non-constructor");
    }
    static_assert(sizeof(Local<Value>) == sizeof(JSValue), "Local<Value> and JSValue must have the same size");

    int  argc = static_cast<int>(args.size());
    auto argv = reinterpret_cast<JSValueConst*>(const_cast<Local<Value>*>(args.data()));

    auto ctx = qjs_backend::QjsHelper::currentContextChecked();
    auto ret = JS_CallConstructor(ctx, impl_, argc, argv);
    qjs_backend::QjsHelper::rethrowException(ret);
    EngineScope::currentEngineChecked().pumpPendingJobs();
    return ValueHelper::wrap<Value>(ret);
}


// Display and instantiate all handles to avoid undefined symbols
//  caused by some handles not being instantiated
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
