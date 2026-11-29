#pragma once
#include "Reference.h"

#include <functional>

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

    // Engine currently associated with this handle; nullptr after the engine
    // destruction flow clears it
    [[nodiscard]] Engine* getEngine() const;

protected:
    void track(Engine* engine);
    void untrack();
    // Defers the release of this handle's JS values to the engine destruction
    // queue, keeping this object alive during the callback
    void deferOwnRelease(std::function<void()>&& fn);
};


template <typename T>
class TrackedGlobal final : public ITrackedHandle {
    Global<T> global_;

public:
    explicit TrackedGlobal(Local<T>&& local) {
        global_.reset(local);
        if (auto engine = global_.engine()) {
            this->track(engine);
        }
    }

    void onEngineDestroy() override {
        // Global/Weak are move-only; wrap them in a shared_ptr to form a
        // copyable closure
        deferOwnRelease([g = std::make_shared<Global<T>>(std::move(global_))] { g->reset(); });
    }

    [[nodiscard]] Global<T>& global() { return global_; }

    [[nodiscard]] static std::shared_ptr<TrackedGlobal> create(Local<T>&& local) {
        return std::make_shared<TrackedGlobal>(std::move(local));
    }
};

template <typename T>
class TrackedWeak final : public ITrackedHandle {
    Weak<T> weak_;

public:
    explicit TrackedWeak(Local<T>&& weak) {
        weak_.reset(weak);
        if (auto engine = weak_.engine()) {
            this->track(engine);
        }
    }

    void onEngineDestroy() override {
        // Global/Weak are move-only; wrap them in a shared_ptr to form a
        // copyable closure
        deferOwnRelease([w = std::make_shared<Weak<T>>(std::move(weak_))] { w->reset(); });
    }

    [[nodiscard]] Weak<T>& weak() { return weak_; }

    [[nodiscard]] static std::shared_ptr<TrackedWeak> create(Local<T>&& local) {
        return std::make_shared<TrackedWeak>(std::move(local));
    }
};


} // namespace jspp