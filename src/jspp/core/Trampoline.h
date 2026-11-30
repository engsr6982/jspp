#pragma once
#include "Fwd.h"
#include "jspp/core/TrackedHandle.h"
#include "jspp/core/Value.h"

#include "jspp-backend/traits/TraitEngine.h"

#include <memory>

namespace jspp {


class enable_trampoline {
    friend class Engine;
    friend internal::ImplType<Engine>::type;

    std::shared_ptr<TrackedWeak<Object>> object_{nullptr};
    // Strong reference pinning the script object after the ownership transfer;
    // released when the trampoline is destroyed
    std::shared_ptr<TrackedGlobal<Object>> pinned_{nullptr};

protected:
    // Mix-in base, never a deletion path: instances are deleted through the
    // polymorphic primary base (or the owning holder), and this base
    // participates as a subobject. The protected non-virtual destructor also
    // blocks external `delete` through a pointer of this base type.
    enable_trampoline() = default;
    ~enable_trampoline();

    // Reads the current engine through the tracked handle; returns nullptr
    // once the engine destruction flow clears the handle's engine pointer
    Engine* getEngine() const;

    Local<Value> getThis() const;

    Local<Value> getOverride(Local<String> const& methodName) const;

public:
    // Called by the owning holder's release_ownership on the ownership
    // transfer; upgrades the script handle to a strong reference to keep the
    // script implementation alive. Idempotent: repeated calls add no extra
    // reference.
    void pinScript();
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
