#include "StubHelper.h"
#include "jspp/core/EngineScope.h"
#include "jspp/core/Exception.h"
#include "jspp/core/Reference.h"
#include "jspp/core/Value.h"
#include "jspp/core/ValueHelper.h"

#include "StubReference.inl"

namespace jspp {

// Value lifecycle
Value::Value(BackendImpl raw) noexcept : impl_{raw} {}
Value::~Value()                           = default;
Value::Value(Value const&)                = default;
Value::Value(Value&&) noexcept            = default;
Value& Value::operator=(Value const&)     = default;
Value& Value::operator=(Value&&) noexcept = default;


bool Value::isNull() const {
    // TODO: implement this
    return false;
}
bool Value::isUndefined() const {
    // TODO: implement this
    return false;
}
bool Value::isNullOrUndefined() const {
    // TODO: implement this
    return false;
}
bool Value::isBoolean() const {
    // TODO: implement this
    return false;
}
bool Value::isNumber() const {
    // TODO: implement this
    return false;
}
bool Value::isBigInt() const {
    // TODO: implement this
    return false;
}
bool Value::isString() const {
    // TODO: implement this
    return false;
}
bool Value::isSymbol() const {
    // TODO: implement this
    return false;
}
bool Value::isObject() const {
    // TODO: implement this
    return false;
}
bool Value::isArray() const {
    // TODO: implement this
    return false;
}
bool Value::isFunction() const {
    // TODO: implement this
    return false;
}
bool Value::isPromise() const {
    // TODO: implement this
    return false;
}
bool Value::isProxy() const {
    // TODO: implement this
    return false;
}


Local<Value> Value::asValue() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}
Local<Null> Value::asNull() const {
    if (isNull()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Null");
}
Local<Undefined> Value::asUndefined() const {
    if (isUndefined()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Undefined");
}
Local<Boolean> Value::asBoolean() const {
    if (isBoolean()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Boolean");
}
Local<Number> Value::asNumber() const {
    if (isNumber()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Number");
}
Local<BigInt> Value::asBigInt() const {
    if (isBigInt()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to BigInt");
}
Local<String> Value::asString() const {
    if (isString()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to String");
}
Local<Symbol> Value::asSymbol() const {
    if (isSymbol()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Symbol");
}
Local<Object> Value::asObject() const {
    if (isObject()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Object");
}
Local<Array> Value::asArray() const {
    if (isArray()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Array");
}
Local<Function> Value::asFunction() const {
    if (isFunction()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Function");
}
Local<Promise> Value::asPromise() const {
    if (isPromise()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Promise");
}
Local<Proxy> Value::asProxy() const {
    if (isProxy()) throw Exception{"Not Implemented"}; // TODO: implement this
    throw Exception("cannot convert to Proxy");
}

Local<String> Value::toString() {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

void Value::reset() {
    // TODO: implement this
}

bool Value::strictlyEquals(Value const& other) const {
    // TODO: implement this
    return false;
}


bool Boolean::getValue() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}
Boolean::operator bool() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}


int Number::getInt32() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}
float Number::getFloat() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}
double Number::getDouble() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}


int64_t BigInt::getInt64() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}
uint64_t BigInt::getUint64() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}


int String::length() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}
std::string String::getValue() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}


Local<Value> Symbol::getDescription() {
    // TODO: implement this
    throw Exception{"Not implemented"};
}


bool Object::has(Local<String> const& key) const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

Local<Value> Object::get(Local<String> const& key) const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

void Object::set(Local<String> const& key, Local<Value> const& value) {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

void Object::remove(Local<String> const& key) {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

std::vector<Local<String>> Object::getOwnPropertyNames() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

bool Object::instanceof(Local<Value> const& type) const {
    if (!type->isObject()) {
        return false;
    }
    // TODO: implement this
    throw Exception{"Not implemented"};
}

bool Object::defineOwnProperty(Local<String> const& key, Local<Value> const& value, PropertyAttribute attrs) const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

// todo: wait PropertyDescriptor implementation
// bool Object::defineProperty(Local<String> const& key, PropertyDescriptor& desc) const {
//     // TODO: implement
//     return false;
// }


size_t Array::length() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

Local<Value> Array::get(size_t index) const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

void Array::set(size_t index, Local<Value> const& value) {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

void Array::push(Local<Value> const& value) {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

void Array::clear() {
    // TODO: implement this
    throw Exception{"Not implemented"};
}


bool Function::isAsyncFunction() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

bool Function::isConstructor() const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

Local<Value> Function::call(Local<Value> const& thiz, std::span<const Local<Value>> args) const {
    // TODO: implement this
    throw Exception{"Not implemented"};
}

Local<Value> Function::callAsConstructor(std::span<const Local<Value>> args) const {
    if (!isConstructor()) {
        throw std::logic_error("Function::callAsConstructor called on non-constructor");
    }
    // TODO: implement this
    throw Exception{"Not implemented"};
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
