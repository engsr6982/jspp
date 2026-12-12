#pragma once
#include "Fwd.h"
#include "jspp/core/NativeInstance.h"
#include "jspp/core/TrackedHandle.h"
#include "jspp/core/Value.h"

#include "jspp-backend/traits/TraitEngine.h"

#include <memory>

namespace jspp {

class enable_trampoline;
struct InstancePayload;

namespace binding {
namespace detail {
template <typename T>
struct GenericTypeConverter;
} // namespace detail
template <typename T, typename Holder>
class PointerNativeInstance;
} // namespace binding

namespace detail {

template <typename T>
consteval bool typeIsTrampoline() {
    if constexpr (!std::is_class_v<T>) {
        return false;
    } else {
        return std::is_polymorphic_v<T> && std::is_base_of_v<enable_trampoline, T>;
    }
}

} // namespace detail

/// Whether T is a trampoline: polymorphic and derived from enable_trampoline.
template <typename T>
constexpr bool is_trampoline_v = detail::typeIsTrampoline<std::remove_cv_t<T>>();

/**
 * @brief Mix-in that routes C++ virtual calls to overrides written in script.
 *
 * A registered class derives from this base and from a polymorphic interface. Script can then
 * subclass it and implement the interface methods: JSPP_OVERRIDE and JSPP_OVERRIDE_PURE look the
 * method up on the script wrapper and call it in place of the C++ implementation. The constructor
 * callback installs the back reference, so the script subclass has to create the instance.
 *
 * @note The override is reachable while the script wrapper exists.
 * @note A std::unique_ptr transfer keeps the wrapper alive from the instance. A std::shared_ptr
 *       conversion keeps it alive from the C++ references.
 * @warning A class that also derives std::enable_shared_from_this cannot use shared_from_this()
 *          reliably. A script-created instance throws std::bad_weak_ptr on every call until it
 *          has been passed to C++ as std::shared_ptr once, and it throws again after the last such
 *          C++ reference is released while the wrapper is still alive. The next std::shared_ptr
 *          conversion restores it. jspp does not add either gap to instances constructed by C++;
 *          their shared_from_this behavior matches plain C++. The cause is that jspp keeps the
 *          script reference on a control block it creates at the conversion, and the registration
 *          shared_from_this depends on cannot exist before the first conversion or after the last
 *          C++ reference.
 * @note Returning std::shared_ptr<T> of a trampoline class that also derives
 *       std::enable_shared_from_this to script is rejected at compile time.
 * @note A script-created instance is held by std::unique_ptr<T> unless the binding declares
 *       defClass<T, std::shared_ptr<T>>(...). The shared holder does not require
 *       enable_shared_from_this.
 * @note Returning an instance that already has a wrapper returns that wrapper.
 */
class enable_trampoline {
    friend class Engine;
    friend class NativeInstance;
    friend internal::ImplType<Engine>::type;
    template <typename T, typename Holder>
    friend class binding::PointerNativeInstance;
    template <typename T>
    friend struct binding::detail::GenericTypeConverter;

    // Weak handle to the bound wrapper, installed by Engine::initClassTrampoline. A null handle
    // leaves the C++ implementation in place.
    std::shared_ptr<TrackedWeak<Object>> object_{nullptr};
    // Strong handle to the same wrapper. Taken at a std::unique_ptr transfer, released with this
    // instance.
    std::shared_ptr<TrackedGlobal<Object>> pinned_{nullptr};
    // Link shared with the fixture that holds the object.
    std::shared_ptr<TrampolineLink> link_{nullptr};

private:
    /// Strong handle to the bound wrapper. Null when there is none, or the engine is shutting down.
    std::shared_ptr<TrackedGlobal<Object>> getThisGlobal();

    /// Stores the strong handle, so the wrapper outlives the script reference while C++ owns the
    /// instance. Does nothing when a handle is already stored.
    void pinScriptThis();

    /// Releases the handle and clears the link. Called by NativeInstance::unlinkTrampoline.
    void resetScriptThis() noexcept;

protected:
    enable_trampoline() = default;
    ~enable_trampoline();

    // Reads the current engine through the tracked handle; returns nullptr
    // once the engine destruction flow clears the handle's engine pointer
    Engine* getEngine() const;

    Local<Value> getOverride(Local<String> const& methodName) const;

    /**
     * @brief The script wrapper, which is the JS object `this` refers to inside an override.
     *
     * Empty when no wrapper is bound or the engine is being destroyed.
     */
    Local<Value> getThis() const;
};


struct TrampolineGuard {
    struct Frame {
        const void* obj;
        const void* methodId;
        Frame*      prev;
    };

    bool  is_recursive = false;
    Frame frame{};

    TrampolineGuard(const void* o, const void* m);
    ~TrampolineGuard();

private:
    static thread_local Frame* gTrampolineStack;
};

namespace binding {
template <typename T>
decltype(auto) toCpp(Local<Value> const& value);
template <typename T>
struct OverrideReturner {
    static T convert(Local<Value> const& val) {
        // Delay template instantiation to avoid errors caused by assertions.
        return jspp::binding::toCpp<T>(val);
    }
};

template <>
struct OverrideReturner<void> {
    static void convert(Local<Value> const&) {}
};

} // namespace binding

} // namespace jspp

#define JSPP_OVERRIDE_IMPL(RETURN_TYPE, BASE_CLASS, SCRIPTMETHOD, METHOD, ...)                                         \
    {                                                                                                                  \
        /* Every member function body has its own static local variable at a  */                                       \
        /* unique address; that address is used as the methodId.              */                                       \
        static const char       __jspp_method_id = 0;                                                                  \
        ::jspp::TrampolineGuard __guard{this, &__jspp_method_id};                                                      \
        if (!__guard.is_recursive) {                                                                                   \
            /* Skip the script lookup when the engine is destroyed; the call    */                                     \
            /* falls through to the base-class implementation or the pure       */                                     \
            /* virtual exception path.                                          */                                     \
            if (auto* __jspp_engine = this->getEngine()) {                                                             \
                ::jspp::EngineScope __lock{__jspp_engine};                                                             \
                auto                _maybe_override_ = this->getOverride(::jspp::String::newString(SCRIPTMETHOD));     \
                if (_maybe_override_.isFunction()) {                                                                   \
                    auto _override_fn_ = _maybe_override_.asFunction();                                                \
                    auto value =                                                                                       \
                        ::jspp::binding::call(_override_fn_, this->getThis().asObject() __VA_OPT__(, ) __VA_ARGS__);   \
                    return ::jspp::binding::OverrideReturner<RETURN_TYPE>::convert(value);                             \
                }                                                                                                      \
            }                                                                                                          \
        }                                                                                                              \
    }


#define JSPP_OVERRIDE(RETURN_TYPE, BASE_CLASS, SCRIPTMETHOD, METHOD, ...)                                              \
    JSPP_OVERRIDE_IMPL(RETURN_TYPE, BASE_CLASS, SCRIPTMETHOD, METHOD, __VA_ARGS__)                                     \
    /* 1. Recursive call (super.onLoad) */                                                                             \
    /* 2. Not overridden by the script (nativeFunctionTag_ hit) */                                                     \
    /* Run the C++ default implementation */                                                                           \
    return BASE_CLASS::METHOD(__VA_ARGS__)

// virtual void xxx() = 0;
#define JSPP_OVERRIDE_PURE(RETURN_TYPE, BASE_CLASS, SCRIPTMETHOD, METHOD, ...)                                         \
    JSPP_OVERRIDE_IMPL(RETURN_TYPE, BASE_CLASS, SCRIPTMETHOD, METHOD, __VA_ARGS__)                                     \
    /* Being pure virtual, a script-side super.method() call either does     */                                        \
    /* nothing or throws.                                                    */                                        \
    if constexpr (!std::is_void_v<RETURN_TYPE>) {                                                                      \
        throw ::jspp::Exception(                                                                                       \
            "Tried to call pure virtual function: " #BASE_CLASS "::" #METHOD "(JS: " #SCRIPTMETHOD ")",                \
            ::jspp::Exception::Type::TypeError                                                                         \
        );                                                                                                             \
    }
