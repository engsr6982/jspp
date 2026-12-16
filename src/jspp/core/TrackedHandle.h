#pragma once
#include "Concepts.h"
#include "Reference.h"

#include <functional>
#include <type_traits>

namespace jspp {

class Engine;

class ITrackedHandle {
    friend class Engine;

    ITrackedHandle* prev_   = nullptr;
    ITrackedHandle* next_   = nullptr;
    Engine*         engine_ = nullptr;

public:
    virtual ~ITrackedHandle();

    // Called when the engine dies. Implementations must not touch the engine
    // runtime: move the JS values into the engine's deferred queue via
    // deferOwnRelease, otherwise the finalizer cascade re-enters this handle
    virtual void onEngineDestroy() = 0;

    // Engine currently associated with this handle; nullptr once the handle
    // is untracked, by either its own destruction or the engine destruction
    // flow
    [[nodiscard]] Engine* getEngine() const;

protected:
    void track(Engine* engine);
    void untrack();
    // Defers the release of this handle's JS values to the engine destruction
    // queue, keeping this object alive during the callback
    void deferOwnRelease(std::function<void()>&& fn);
};


template <typename T>
class TrackedScriptHandle final : public ITrackedHandle {
    using trait = concepts::HandleTraits<std::remove_cvref_t<T>>;
    static_assert(
        trait::is_global || trait::is_weak,
        "TrackedScriptHandle must be instantiated with a Global or Weak handle type"
    );

    using type       = typename trait::type; // Global<T> or Weak<T>
    using value_type = typename trait::value_type;

    T handle_;

    void onEngineDestroy() override {
        // Global/Weak are move-only; wrap them in a shared_ptr to form a
        // copyable closure
        deferOwnRelease([g = std::make_shared<type>(std::move(handle_))] { g->reset(); });
    }

public:
    explicit TrackedScriptHandle(Local<value_type>&& handle) {
        handle_.reset(handle);
        if (auto engine = handle_.engine()) {
            this->track(engine);
        }
    }

    [[nodiscard]] T& handle() { return handle_; }

    [[nodiscard]] T& get() { return handle_; }

    template <typename U = T>
    [[nodiscard]] static std::shared_ptr<TrackedScriptHandle<U>> create(Local<value_type>&& local) {
        return std::make_shared<TrackedScriptHandle<U>>(std::move(local));
    }
};

template <concepts::WrapType T>
using TrackedGlobal = TrackedScriptHandle<Global<T>>;

template <concepts::WrapType T>
using TrackedWeak = TrackedScriptHandle<Weak<T>>;

} // namespace jspp