#pragma once
#include "Concepts.h"
#include "Fwd.h"
#include "jspp/Macro.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "jspp-backend/traits/TraitEngine.h"
#include "jspp-backend/traits/TraitReference.h"
#include "jspp-backend/traits/TraitValue.h"


namespace jspp {

enum class ValueKind : uint8_t {
    kUndefined,
    kNull,
    kBoolean,
    kNumber,
    kBigInt,
    kString,
    kSymbol,
    kObject,
    kArray,
    kFunction,
    kPromise,
    kProxy,
};

/**
 * Gates the lifecycle of a Value-derived handle class: protected destructor and
 * raw-handle constructor, with Local and ValueHelper as the only access paths.
 * The raw handle constructor adopts the backend handle without duplicating it;
 * the copy operations duplicate it (backend-defined in Value).
 * BASE is the direct base class of CLASS_NAME.
 */
#define JSPP_VALUE_HANDLE_LIFECYCLE(CLASS_NAME, BASE)                                                                  \
protected:                                                                                                             \
    ~CLASS_NAME() = default;                                                                                           \
    explicit CLASS_NAME(typename internal::ImplType<Value>::type raw) : BASE{raw} {}                                   \
    CLASS_NAME(CLASS_NAME const&)                = default;                                                            \
    CLASS_NAME(CLASS_NAME&&) noexcept            = default;                                                            \
    CLASS_NAME& operator=(CLASS_NAME const&)     = default;                                                            \
    CLASS_NAME& operator=(CLASS_NAME&&) noexcept = default;                                                            \
    template <typename>                                                                                                \
    friend class Local;                                                                                                \
    friend struct ValueHelper;

/**
 * @brief Untyped JavaScript value handle.
 * @note  The raw backend handle lives here and is owned by this object; the
 *        derived classes only add typed accessors. Lifecycle operations are
 *        defined per backend. Instances are created exclusively through
 *        Local, factories and ValueHelper.
 */
class Value {
    template <typename>
    friend class Local;
    template <typename>
    friend class Global;
    template <typename>
    friend class Weak;
    friend struct ValueHelper;

protected:
    using BackendImpl = typename internal::ImplType<Value>::type;

    Value() noexcept;                         // empty handle
    explicit Value(BackendImpl raw) noexcept; // adopt a backend raw handle
    ~Value();
    Value(Value const&);
    Value(Value&&) noexcept;
    Value& operator=(Value const&);
    Value& operator=(Value&&) noexcept;

    BackendImpl impl_;

public:
    [[nodiscard]] ValueKind kind() const;

    [[nodiscard]] bool isNull() const;
    [[nodiscard]] bool isUndefined() const;
    [[nodiscard]] bool isNullOrUndefined() const; // null or undefined
    [[nodiscard]] bool isBoolean() const;
    [[nodiscard]] bool isNumber() const;
    [[nodiscard]] bool isBigInt() const;
    [[nodiscard]] bool isString() const;
    [[nodiscard]] bool isSymbol() const;
    [[nodiscard]] bool isObject() const;
    [[nodiscard]] bool isArray() const;
    [[nodiscard]] bool isFunction() const;
    [[nodiscard]] bool isPromise() const;
    [[nodiscard]] bool isProxy() const;

    /**
     * @brief Handle downcasts toward concrete types. Throw when the runtime
     *        value does not match the requested type.
     */
    [[nodiscard]] Local<Value>     asValue() const;
    [[nodiscard]] Local<Null>      asNull() const;
    [[nodiscard]] Local<Undefined> asUndefined() const;
    [[nodiscard]] Local<Boolean>   asBoolean() const;
    [[nodiscard]] Local<Number>    asNumber() const;
    [[nodiscard]] Local<BigInt>    asBigInt() const;
    [[nodiscard]] Local<String>    asString() const;
    [[nodiscard]] Local<Symbol>    asSymbol() const;
    [[nodiscard]] Local<Object>    asObject() const;
    [[nodiscard]] Local<Array>     asArray() const;
    [[nodiscard]] Local<Function>  asFunction() const;
    [[nodiscard]] Local<Promise>   asPromise() const;
    [[nodiscard]] Local<Proxy>     asProxy() const;

    /**
     * @brief Equivalent to the asXxx() family above.
     * @tparam T one of the value classes supported by asXxx()
     */
    template <concepts::WrapType T>
    [[nodiscard]] Local<T> as() const;

    Local<String> toString();

    void reset(); // Clear the current handle

    /** Strict equality, backend-defined. Backs Local::operator==. */
    [[nodiscard]] bool strictlyEquals(Value const& other) const;
};

class Null : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(Null, Value)
public:
    Null() = delete;
    [[nodiscard]] static Local<Null> newNull();
};

class Undefined : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(Undefined, Value)
public:
    Undefined() = delete;
    [[nodiscard]] static Local<Undefined> newUndefined();
};

class Boolean : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(Boolean, Value)
public:
    Boolean() = delete;
    [[nodiscard]] static Local<Boolean> newBoolean(bool b);

    [[nodiscard]] bool getValue() const;

    operator bool() const;
};

class Number : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(Number, Value)
public:
    Number() = delete;
    [[nodiscard]] static Local<Number> newNumber(double d);
    [[nodiscard]] static Local<Number> newNumber(int32_t i32);
    [[nodiscard]] static Local<Number> newNumber(float f);
    [[nodiscard]] static Local<Number> newNumber(uint32_t u32);

    [[nodiscard]] int    getInt32() const;
    [[nodiscard]] float  getFloat() const;
    [[nodiscard]] double getDouble() const;

    template <typename T>
        requires std::is_integral_v<T> || std::is_floating_point_v<T>
    [[nodiscard]] T getValueAs() const {
        return static_cast<T>(getDouble());
    }
};

class BigInt : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(BigInt, Value)
public:
    BigInt() = delete;

    [[nodiscard]] static Local<BigInt> newBigInt(int64_t i);

    [[nodiscard]] static Local<BigInt> newBigIntUnsigned(uint64_t i);

    [[nodiscard]] int64_t  getInt64() const;
    [[nodiscard]] uint64_t getUint64() const;
};

class String : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(String, Value)
public:
    String() = delete;
    [[nodiscard]] static Local<String> newString(const char* str);
    [[nodiscard]] static Local<String> newString(std::string const& str);
    [[nodiscard]] static Local<String> newString(std::string_view sv);

    [[nodiscard]] int         length() const;
    [[nodiscard]] std::string getValue() const;
};

class Symbol : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(Symbol, Value)
public:
    Symbol() = delete;
    [[nodiscard]] static Local<Symbol> newSymbol();
    [[nodiscard]] static Local<Symbol> newSymbol(std::string_view description);
    [[nodiscard]] static Local<Symbol> newSymbol(const char* description);
    [[nodiscard]] static Local<Symbol> newSymbol(std::string const& description);

    [[nodiscard]] static Local<Symbol> forKey(Local<String> const& str); // JavaScript: Symbol.for

    Local<Value> getDescription(); // maybe undefined
};

/** Ordinary object base: per ECMA-262, Function, Array, Promise and Proxy are objects. */
class Object : public Value {
    JSPP_VALUE_HANDLE_LIFECYCLE(Object, Value)
public:
    Object() = delete;
    [[nodiscard]] static Local<Object> newObject();

    [[nodiscard]] bool has(Local<String> const& key) const;

    [[nodiscard]] Local<Value> get(Local<String> const& key) const;

    void set(Local<String> const& key, Local<Value> const& value);

    void remove(Local<String> const& key);

    [[nodiscard]] std::vector<Local<String>> getOwnPropertyNames() const;

    [[nodiscard]] std::vector<std::string> getOwnPropertyNamesAsString() const;

    [[nodiscard]] bool instanceof(Local<Value> const& type) const;

    [[nodiscard]] bool defineOwnProperty(
        Local<String> const& key,
        Local<Value> const&  value,
        PropertyAttribute    attrs = PropertyAttribute::None
    ) const;

    // todo: wait PropertyDescriptor implementation
    // [[nodiscard]] bool defineProperty(Local<String> const& key, PropertyDescriptor& desc) const;
};

class Function : public Object {
    JSPP_VALUE_HANDLE_LIFECYCLE(Function, Object)
public:
    Function() = delete;

    [[nodiscard]] static Local<Function> newFunction(FunctionCallback&& callback);

    [[nodiscard]] bool isAsyncFunction() const; // JavaScript: async function

    [[nodiscard]] bool isConstructor() const; // JavaScript: class

    Local<Value> call(Local<Value> const& thiz) const;

    Local<Value> call(Local<Value> const& thiz, std::span<const Local<Value>> args) const;

    Local<Value> call(Local<Value> const& thiz, std::initializer_list<Local<Value>> args) const;

    [[nodiscard]] Local<Value> callAsConstructor() const;

    [[nodiscard]] Local<Value> callAsConstructor(std::span<const Local<Value>> args) const;

    [[nodiscard]] Local<Value> callAsConstructor(std::initializer_list<Local<Value>> args) const;
};

class Array : public Object {
    JSPP_VALUE_HANDLE_LIFECYCLE(Array, Object)
public:
    Array() = delete;
    [[nodiscard]] static Local<Array> newArray(size_t length = 0);

    [[nodiscard]] size_t length() const;

    [[nodiscard]] Local<Value> get(size_t index) const;

    void set(size_t index, Local<Value> const& value);

    void push(Local<Value> const& value);

    void clear(); // remove all elements

    Local<Value> operator[](size_t index) const;
};

class Promise : public Object {
    JSPP_VALUE_HANDLE_LIFECYCLE(Promise, Object)
public:
    Promise() = delete;

    /**
     * @brief Create a new promise resolved with value.
     * @note  Always returns a new promise. A thenable value is adopted
     *        asynchronously per ECMA resolution semantics; this is not the
     *        Promise.resolve identity shortcut.
     */
    [[nodiscard]] static Local<Promise> resolved(Local<Value> const& value);

    /**
     * @brief Create an already rejected promise.
     */
    [[nodiscard]] static Local<Promise> rejected(Local<Value> const& reason);

    [[nodiscard]] PromiseState state() const;

    /**
     * @brief Get the fulfillment value or rejection reason.
     * @note  Throws if the promise is still pending.
     */
    [[nodiscard]] Local<Value> result() const;

    /** JavaScript: Promise.prototype.then (native engine API per backend) */
    [[nodiscard]] Local<Promise> then(Local<Function> const& onFulfilled, Local<Function> const& onRejected) const;

    [[nodiscard]] Local<Promise> then(Local<Function> const& onFulfilled) const;

    /** JavaScript: Promise.prototype.catch */
    [[nodiscard]] Local<Promise> catchError(Local<Function> const& onRejected) const;
};

/**
 * @brief Native engine Proxy (ECMA ProxyCreate).
 * @note  Trap dispatch and invariant checks are engine-side; the handler is
 *        an ordinary object whose traps may be native functions
 *        (Function::newFunction) or script functions.
 * @note  No C++-side revoke API: newProxy() does not return the ECMAScript
 *        revoker. Proxies created by script-side Proxy.revocable() can still
 *        be held and used.
 */
class Proxy : public Object {
    JSPP_VALUE_HANDLE_LIFECYCLE(Proxy, Object)
public:
    Proxy() = delete;

    /**
     * @brief ECMAScript ProxyCreate: proxying target with handler.
     */
    [[nodiscard]] static Local<Proxy> newProxy(Local<Object> const& target, Local<Object> const& handler);

    /**
     * @brief Read the [[ProxyTarget]] internal slot.
     * @note  Host reflection, not part of the ECMAScript JS API.
     *        Returns null after the proxy is revoked.
     */
    [[nodiscard]] Local<Value> target() const;

    /**
     * @brief Read the [[ProxyHandler]] internal slot.
     * @note  Host reflection. Returns null after the proxy is revoked.
     */
    [[nodiscard]] Local<Value> handler() const;
};

class Engine; // forward declaration
class Arguments {
    using BackendImpl = internal::ImplType<Arguments>::type;
    BackendImpl impl_;

    friend Engine;
    friend internal::ImplType<Engine>::type;

public:
    explicit Arguments(BackendImpl impl); // for Function、Engine、BackendEngineImpl

    JSPP_DISABLE_COPY_MOVE(Arguments);

    [[nodiscard]] Engine* engine() const;

    [[nodiscard]] bool hasThiz() const;

    [[nodiscard]] Local<Object> thiz() const; // this

    [[nodiscard]] size_t length() const;

    Local<Value> operator[](size_t index) const;
};


} // namespace jspp
